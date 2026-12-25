// SPDX-License-Identifier: MPL-2.0
// Copyright (C) 2026 the Crescent project
// Implements lib/cloudy_fx.h around vendored, unmodified Mutable Instruments Clouds DSP
// (Emilie Gillet, MIT), tailored for the M-VAVE FM-1's SRAM and Core-2 real-time budget:
//   - Cloudy Stretch:        clouds::WSOLASamplePlayer + clouds::Correlator + Diffuser + LP/HP SVF
//   - Cloudy Looping Delay:  clouds::LoopingSamplePlayer + clouds::PitchShifter + Diffuser + LP/HP SVF
//   - Cloudy Spectral:       2x decimated (22.05 kHz) 2048-pt stmlib::ShyFFT + clouds::FrameTransformation,
//                            pipelined across 4 audio blocks per 512-sample hop so peak Core-2 work stays ~1 ms.
#include "cloudy_fx.h"
#include "rings_dsp.h"

#include <cstring>
#include <new>

#include "stmlib/dsp/dsp.h"
#include "stmlib/dsp/filter.h"
#include "stmlib/dsp/units.h"

#include "clouds/dsp/audio_buffer.h"
#include "clouds/dsp/correlator.h"
#include "clouds/dsp/frame.h"
#include "clouds/dsp/fx/diffuser.h"
#include "clouds/dsp/fx/pitch_shifter.h"
#include "clouds/dsp/looping_sample_player.h"
#include "clouds/dsp/parameters.h"
#include "clouds/resources.h"

#if defined(__clang__) && defined(__has_attribute)
#if __has_attribute(minsize)
#define CW_MINSIZE __attribute__((minsize))
#else
#define CW_MINSIZE
#endif
#else
#define CW_MINSIZE
#endif

namespace {

static const uint32_t kCloudyMagic = 0x434C4459u; // "CLDY"
static const size_t kSubBlock = 32;

static inline uintptr_t align8(uintptr_t p) { return (p + 7u) & ~uintptr_t(7u); }

// ---------------------------------------------------------------------------
// Precomputed rotation phasor for 2048-pt ShyFFT (num_passes = 11, passes 3..10).
// Avoids calling libm cosf/sinf on pi32v2 (which could pull soft-double helpers).
// ---------------------------------------------------------------------------
template <typename T, size_t num_passes>
class CloudyRotationPhasor {
 public:
  CloudyRotationPhasor() {}
  ~CloudyRotationPhasor() {}

  void Init() {}

  inline void Start(size_t pass) {
    static const float kLut[16] = {
      0.9238795325f, 0.3826834324f,  // pass 3: pi/8
      0.9807852804f, 0.1950903220f,  // pass 4: pi/16
      0.9951847267f, 0.0980171403f,  // pass 5: pi/32
      0.9987954562f, 0.0490676743f,  // pass 6: pi/64
      0.9996988187f, 0.0245412285f,  // pass 7: pi/128
      0.9999247018f, 0.0122715383f,  // pass 8: pi/256
      0.9999811753f, 0.0061358846f,  // pass 9: pi/512
      0.9999952938f, 0.0030679568f,  // pass 10: pi/1024
    };
    size_t idx = (pass - 3) << 1;
    cos_ = real_ = kLut[idx];
    sin_ = imag_ = kLut[idx + 1];
  }

  inline void Rotate() {
    T tmp = cos_ * real_ - sin_ * imag_;
    sin_ = cos_ * imag_ + sin_ * real_;
    cos_ = tmp;
  }

  inline T cos() const { return cos_; }
  inline T sin() const { return sin_; }

 private:
  T cos_, sin_, real_, imag_;
};

// ---------------------------------------------------------------------------
// Shared header at offset 0 (aligned to 8 bytes) of every mode workspace.
// ---------------------------------------------------------------------------
struct CloudyHeader {
  uint32_t magic;
  int32_t mode;
};

// ---------------------------------------------------------------------------
// Local WSOLA window + player wrapping vendored clouds::AudioBuffer and
// clouds::Correlator (avoids upstream window.h missing done_=false in Start()).
// ---------------------------------------------------------------------------
static const int32_t kMaxWSOLASize = 1024;

struct CloudyWSOLAWindow {
  int32_t first_sample;
  int32_t phase;
  int32_t phase_increment;
  float env_inc;
  bool done;
  bool half;
  bool regenerated;

  void Init() {
    first_sample = 0;
    phase = 0;
    phase_increment = 65536;
    env_inc = 0.001f;
    done = true;
    half = false;
    regenerated = false;
  }

  void Start(int32_t buf_size, int32_t start, int32_t width, int32_t inc) {
    int32_t s = start % buf_size;
    if (s < 0) s += buf_size;
    first_sample = s;
    phase = 0;
    phase_increment = inc > 1024 ? inc : 1024;
    env_inc = 2.0f / static_cast<float>(width > 32 ? width : 32);
    done = false;
    half = false;
    regenerated = false;
  }

  inline void OverlapAdd(const clouds::AudioBuffer<clouds::RESOLUTION_16_BIT> &buf, float *out) {
    if (done) return;
    int32_t pi = phase >> 16;
    uint16_t pf = static_cast<uint16_t>(phase & 0xffff);
    int32_t idx = first_sample + pi;
    while (idx >= buf.size()) idx -= buf.size();
    float ep = static_cast<float>(pi) * env_inc;
    done = ep >= 2.0f;
    half = ep >= 1.0f;
    float g = ep >= 1.0f ? (2.0f - ep) : ep;
    if (g < 0.0f) g = 0.0f;
    float s = buf.ReadLinear(idx, pf) * g;
    out[0] += s;
    out[1] += s;
    phase += phase_increment;
  }
};

class CloudyWSOLAPlayer {
 public:
  void Init(clouds::Correlator *correlator) {
    correlator_ = correlator;
    windows_[0].Init();
    windows_[1].Init();
    window_size_ = kMaxWSOLASize / 2;
    smoothed_pitch_ = 0.0f;
    next_pitch_ratio_ = 1.0f;
    correlator_loaded_ = true;
    search_source_ = 0;
    search_target_ = 0;
  }

  void Play(const clouds::AudioBuffer<clouds::RESOLUTION_16_BIT> &buf,
            const clouds::Parameters &p, float *out, size_t size) {
    pitch_ = p.pitch;
    position_ = p.position;
    size_factor_ = p.size;

    if (windows_[0].done && windows_[1].done) {
      windows_[1].regenerated = true;
      ScheduleAlignedWindow(buf, &windows_[0]);
    }

    while (size--) {
      out[0] = 0.0f;
      out[1] = 0.0f;
      windows_[0].OverlapAdd(buf, out);
      windows_[1].OverlapAdd(buf, out);
      for (int i = 0; i < 2; ++i) {
        if (windows_[i].half && !windows_[i].regenerated) {
          windows_[i].regenerated = true;
          ScheduleAlignedWindow(buf, &windows_[1 - i]);
          windows_[1 - i].OverlapAdd(buf, out);
        }
      }
      out += 2;
    }
  }

  void LoadCorrelator(const clouds::AudioBuffer<clouds::RESOLUTION_16_BIT> &buf) {
    if (correlator_loaded_) return;
    float stride = static_cast<float>(window_size_) / 1024.0f;
    CONSTRAIN(stride, 1.0f, 2.0f);
    int32_t inc = static_cast<int32_t>(stride * 65536.0f * (next_pitch_ratio_ < 1.25f ? 1.25f : next_pitch_ratio_));
    int32_t n = ReadSignBits(buf, inc, search_source_, window_size_, correlator_->source());
    ReadSignBits(buf, inc, search_target_ - window_size_, window_size_ * 2, correlator_->destination());
    correlator_->StartSearch(n, search_target_ - window_size_ + (window_size_ >> 1), inc);
    correlator_loaded_ = true;
  }

 private:
  int32_t ReadSignBits(const clouds::AudioBuffer<clouds::RESOLUTION_16_BIT> &buf,
                       int32_t phase_inc, int32_t source, int32_t size, uint32_t *dst) {
    int32_t sz = buf.size();
    source %= sz;
    if (source < 0) source += sz;
    int32_t phase = 0, num_samples = 0;
    uint32_t bits = 0, bit_counter = 0;
    while ((phase >> 16) < size) {
      int32_t integral = source + (phase >> 16);
      if (integral >= sz) integral -= sz;
      float s = buf.ReadZOH(integral, 0);
      bits |= (s > 0.0f ? 1u : 0u);
      if ((bit_counter & 0x1fu) == 0x1fu) {
        dst[bit_counter >> 5] = bits;
        num_samples += 32;
      }
      ++bit_counter;
      bits <<= 1;
      phase += phase_inc;
    }
    while (bit_counter & 0x1fu) {
      if ((bit_counter & 0x1fu) == 0x1fu) {
        dst[bit_counter >> 5] = bits;
        num_samples += 32;
      }
      ++bit_counter;
      bits <<= 1;
    }
    return num_samples;
  }

  void ScheduleAlignedWindow(const clouds::AudioBuffer<clouds::RESOLUTION_16_BIT> &buf,
                             CloudyWSOLAWindow *win) {
    int32_t next_pos = correlator_->best_match();
    correlator_loaded_ = false;
    win->Start(buf.size(), next_pos - (window_size_ >> 1), window_size_,
               static_cast<int32_t>(next_pitch_ratio_ * 65536.0f));

    float err = pitch_ - smoothed_pitch_;
    float sgn = err < 0.0f ? -1.0f : 1.0f;
    err *= sgn;
    if (err >= 12.0f) err = 12.0f;
    smoothed_pitch_ += err * sgn;
    next_pitch_ratio_ = stmlib::SemitonesToRatio(smoothed_pitch_);
    float inv_ratio = stmlib::SemitonesToRatio(-smoothed_pitch_);

    float sf = stmlib::SemitonesToRatio((size_factor_ - 1.0f) * 48.0f);
    int32_t new_ws = static_cast<int32_t>(sf * static_cast<float>(kMaxWSOLASize));
    CONSTRAIN(new_ws, 256, kMaxWSOLASize);
    if (new_ws - window_size_ > 64 || window_size_ - new_ws > 64) {
      window_size_ += (new_ws - window_size_) >> 3;
      window_size_ &= ~3;
    }

    int32_t limit = buf.size() - static_cast<int32_t>(2.0f * window_size_ * inv_ratio) - 2 * window_size_;
    if (limit < 0) limit = 0;
    int32_t target = buf.head() - static_cast<int32_t>(static_cast<float>(limit) * position_) - window_size_;
    search_source_ = next_pos;
    search_target_ = target;
  }

  clouds::Correlator *correlator_;
  CloudyWSOLAWindow windows_[2];
  int32_t window_size_;
  float pitch_, smoothed_pitch_, position_, size_factor_, next_pitch_ratio_;
  bool correlator_loaded_;
  int32_t search_source_, search_target_;
};

// ---------------------------------------------------------------------------
// Mode 0: Cloudy Stretch (WSOLA + Correlator + Diffuser + LP/HP SVF)
// ---------------------------------------------------------------------------
struct StretchState {
  CloudyHeader hdr;
  clouds::AudioBuffer<clouds::RESOLUTION_16_BIT> buffer;
  CloudyWSOLAPlayer wsola;
  clouds::Correlator correlator;
  clouds::Diffuser diffuser;
  stmlib::Svf lp_filter[2];
  stmlib::Svf hp_filter[2];
  stmlib::Svf fb_filter[2];

  clouds::FloatFrame in_blk[kSubBlock];
  clouds::FloatFrame out_blk[kSubBlock];
  clouds::FloatFrame fb_blk[kSubBlock];
  size_t blk_pos;
  float freeze_lp;
  float viz_play01;
  uint8_t wave_peaks[CLOUDY_WAVE_BINS];
  uint8_t wave_bin;

  int16_t tail_buf[kCrossFadeSize + 4];
  uint32_t corr_src[132];
  uint32_t corr_dst[264];
  float diff_buf[2048];
  // Followed in workspace by int16_t audio_mem[audio_samples]
  int32_t audio_samples;
  float inv_audio_samples;
};

// Division-free C1 tanh-matched soft-clipper: unity slope at 0, smooth knee to +-1.0 at |x| = 2.5, NaN->0.
static inline float cloudy_soft_limit(float x) {
  float ax = x < 0.0f ? -x : x;
  if (ax < 2.5f) return x * (1.0f - ax * (0.32f - 0.032f * ax));
  return (x > 0.0f) ? 1.0f : ((x < 0.0f) ? -1.0f : 0.0f);
}

static inline void cloudy_finish_out(clouds::FloatFrame *__restrict out,
                                     clouds::FloatFrame *__restrict fb, size_t n) {
  for (size_t i = 0; i < n; ++i) {
    float l = cloudy_soft_limit(out[i].l * 1.15f);
    float r = cloudy_soft_limit(out[i].r * 1.15f);
    out[i].l = l; out[i].r = r;
    fb[i].l = l;  fb[i].r = r;
  }
}

static CW_MINSIZE void stretch_init(void *base, size_t bytes) {
  StretchState *st = new (base) StretchState();
  st->hdr.magic = kCloudyMagic;
  st->hdr.mode = CLOUDY_MODE_STRETCH;
  st->blk_pos = 0;
  st->freeze_lp = 0.0f;
  st->viz_play01 = 0.0f;
  std::memset(st->wave_peaks, 0, sizeof(st->wave_peaks));
  st->wave_bin = 0;

  uintptr_t audio_addr = align8(reinterpret_cast<uintptr_t>(st) + sizeof(StretchState));
  uintptr_t end_addr = reinterpret_cast<uintptr_t>(base) + bytes;
  int32_t n_samples = audio_addr < end_addr ? static_cast<int32_t>((end_addr - audio_addr) / sizeof(int16_t)) : 0;
  if (n_samples > 70000) n_samples = 70000;
  st->audio_samples = n_samples;
  st->inv_audio_samples = n_samples > 0 ? (1.0f / static_cast<float>(n_samples)) : 0.0f;

  std::memset(st->in_blk, 0, sizeof(st->in_blk));
  std::memset(st->out_blk, 0, sizeof(st->out_blk));
  std::memset(st->fb_blk, 0, sizeof(st->fb_blk));
  std::memset(st->tail_buf, 0, sizeof(st->tail_buf));
  std::memset(st->corr_src, 0, sizeof(st->corr_src));
  std::memset(st->corr_dst, 0, sizeof(st->corr_dst));
  std::memset(st->diff_buf, 0, sizeof(st->diff_buf));

  st->buffer.Init(reinterpret_cast<void *>(audio_addr), n_samples, st->tail_buf);
  st->correlator.Init(st->corr_src, st->corr_dst);
  st->wsola.Init(&st->correlator);
  st->diffuser.Init(st->diff_buf);
  for (int i = 0; i < 2; ++i) {
    st->lp_filter[i].Init();
    st->hp_filter[i].Init();
    st->fb_filter[i].Init();
  }
}

static __attribute__((noinline)) void apply_lofi_crunch(clouds::FloatFrame *__restrict blk, size_t size) {
  // 2:1 sample-hold + nonlinear mu-law companding for classic Clouds Lo-Fi grit (17-entry exact decode LUT).
  static const float kLofiDec[17] = {
    0.00000000f, 0.00826446f, 0.01754386f, 0.02803738f, 0.04000000f,
    0.05376344f, 0.06976744f, 0.08860759f, 0.11111111f, 0.13846154f,
    0.17241379f, 0.21568627f, 0.27272727f, 0.35135135f, 0.46666667f,
    0.65217391f, 1.00000000f
  };
  for (size_t i = 0; i < size; i += 2) {
    float x = cloudy_soft_limit(blk[i].l * 1.35f);
    float ax = x < 0.0f ? -x : x;
    int32_t qi = (ax > 0.001f) ? static_cast<int32_t>((ax * 128.0f) / (1.0f + 7.0f * ax) + 0.5f) : 0;
    if (qi > 16) qi = 16;
    float y = kLofiDec[qi];
    if (x < 0.0f) y = -y;
    blk[i].l = y;
    if (i + 1 < size) blk[i + 1].l = y;
  }
}

static void apply_tone_and_diffuser(
    clouds::Diffuser &diffuser,
    stmlib::Svf lp_filter[2],
    stmlib::Svf hp_filter[2],
    clouds::FloatFrame *out,
    size_t size,
    float texture,
    float feedback,
    float smear,
    float stereo) {
  // Lower 75% of TEXTURE: Clouds' resonant LP (<0.375) -> flat -> HP (>0.375..0.75).
  // Upper 25% of TEXTURE + Page 2 SMEAR: engages Clouds' 4-allpass stereo diffuser wash.
  float diff = (texture > 0.75f ? (texture - 0.75f) * 4.0f : 0.0f) + smear * 0.85f;
  if (diff > 1.0f) diff = 1.0f;
  if (diff > 0.005f) {
    diffuser.set_amount(diff * 0.85f);
    diffuser.Process(out, size);
  }
  float cutoff = texture < 0.75f ? (texture * (4.0f / 3.0f)) : 0.5f;
  if (cutoff < 0.495f) {
    float lp_cutoff = 0.5f * stmlib::SemitonesToRatio((cutoff - 0.5f) * 192.0f);
    CONSTRAIN(lp_cutoff, 0.002f, 0.499f);
    float lpq = 1.0f + 2.2f * (1.0f - feedback) * (0.5f - lp_cutoff);
    lp_filter[0].set_f_q<stmlib::FREQUENCY_FAST>(lp_cutoff, lpq);
    lp_filter[0].Process<stmlib::FILTER_MODE_LOW_PASS>(&out[0].l, &out[0].l, size, 2);
    lp_filter[1].set(lp_filter[0]);
    lp_filter[1].Process<stmlib::FILTER_MODE_LOW_PASS>(&out[0].r, &out[0].r, size, 2);
  }
  if (cutoff > 0.505f) {
    float hp_cutoff = 0.25f * stmlib::SemitonesToRatio((cutoff - 1.0f) * 192.0f);
    CONSTRAIN(hp_cutoff, 0.0005f, 0.45f);
    hp_filter[0].set_f_q<stmlib::FREQUENCY_FAST>(hp_cutoff, 1.0f);
    hp_filter[0].Process<stmlib::FILTER_MODE_HIGH_PASS>(&out[0].l, &out[0].l, size, 2);
    hp_filter[1].set(hp_filter[0]);
    hp_filter[1].Process<stmlib::FILTER_MODE_HIGH_PASS>(&out[0].r, &out[0].r, size, 2);
  }
  // Page 2 STEREO M/S width: 0.0 = mono, 0.5 = natural (identity), 1.0 = wide stereo decorrelation
  if (stereo < 0.495f || stereo > 0.505f) {
    float side_g = stereo * 2.0f;
    for (size_t i = 0; i < size; ++i) {
      float m = 0.5f * (out[i].l + out[i].r);
      float s = 0.5f * (out[i].l - out[i].r) * side_g;
      out[i].l = m + s;
      out[i].r = m - s;
    }
  }
}

static void stretch_render_block(StretchState *__restrict st, const cloudy_params_t *__restrict p) {
  clouds::Parameters params;
  std::memset(&params, 0, sizeof(params));
  params.position = p->position;
  params.size = p->size;
  params.pitch = p->pitch_st;
  params.texture = p->texture;
  params.feedback = p->k3;
  params.stereo_spread = p->stereo;
  params.freeze = p->freeze != 0;

  ONE_POLE(st->freeze_lp, params.freeze ? 1.0f : 0.0f, 0.015f);
  float fb = params.feedback * 0.92f;
  float fb_gain = fb * (1.0f - st->freeze_lp);
  float blk_peak = 0.0f;
  if (fb_gain > 0.002f) {
    float hp_cut = (25.0f + 90.0f * fb * fb) * (1.0f / 44100.0f);
    st->fb_filter[0].set_f_q<stmlib::FREQUENCY_FAST>(hp_cut, 1.0f);
    st->fb_filter[0].Process<stmlib::FILTER_MODE_HIGH_PASS>(&st->fb_blk[0].l, &st->fb_blk[0].l, kSubBlock, 2);
    for (size_t i = 0; i < kSubBlock; ++i) {
      float x = st->in_blk[i].l;
      x += fb_gain * (cloudy_soft_limit(fb_gain * 1.4f * st->fb_blk[i].l + x) - x);
      st->in_blk[i].l = x;
      float ax = x < 0.0f ? -x : x;
      if (ax > blk_peak) blk_peak = ax;
    }
  } else {
    for (size_t i = 0; i < kSubBlock; ++i) {
      float ax = st->in_blk[i].l;
      if (ax < 0.0f) ax = -ax;
      if (ax > blk_peak) blk_peak = ax;
    }
  }
  if (p->lofi) apply_lofi_crunch(st->in_blk, kSubBlock);

  st->buffer.WriteFade(&st->in_blk[0].l, kSubBlock, 2, !params.freeze);
  if (!params.freeze && st->audio_samples > 0) {
    int32_t head = st->buffer.head();
    if (head < 0) head = 0;
    uint32_t bin = static_cast<uint32_t>(static_cast<float>(head) * st->inv_audio_samples * static_cast<float>(CLOUDY_WAVE_BINS));
    if (bin >= CLOUDY_WAVE_BINS) bin = CLOUDY_WAVE_BINS - 1u;
    float pnorm = blk_peak * 1.35f;
    if (pnorm > 1.0f) pnorm = 1.0f;
    uint8_t pv = static_cast<uint8_t>(pnorm * 255.0f);
    if (bin != st->wave_bin) {
      uint32_t cur = st->wave_bin;
      uint32_t steps = 0;
      while (cur != bin && steps < CLOUDY_WAVE_BINS) {
        cur = (cur + 1u) % CLOUDY_WAVE_BINS;
        st->wave_peaks[cur] = (cur == bin) ? pv : 0u;
        ++steps;
      }
      st->wave_bin = static_cast<uint8_t>(bin);
    } else if (pv > st->wave_peaks[bin]) {
      st->wave_peaks[bin] = pv;
    }
  }
  st->wsola.Play(st->buffer, params, &st->out_blk[0].l, kSubBlock);

  // Bounded WSOLA correlation step right inside Core 2 (deterministic, low peak cost).
  st->wsola.LoadCorrelator(st->buffer);
  for (int c = 0; c < 8 && !st->correlator.done(); ++c) {
    st->correlator.EvaluateNextCandidate();
  }

  apply_tone_and_diffuser(st->diffuser, st->lp_filter, st->hp_filter, st->out_blk, kSubBlock,
                          params.texture, fb, p->smear, p->stereo);
  cloudy_finish_out(st->out_blk, st->fb_blk, kSubBlock);

  int32_t sz = st->buffer.size();
  if (sz > 0) {
    int32_t bm = st->correlator.best_match() % sz;
    if (bm < 0) bm += sz;
    st->viz_play01 = static_cast<float>(bm) * st->inv_audio_samples;
  }
}

// ---------------------------------------------------------------------------
// Mode 1: Cloudy Looping Delay (LoopingSamplePlayer + PitchShifter + Diffuser)
// ---------------------------------------------------------------------------
struct LoopState {
  CloudyHeader hdr;
  clouds::AudioBuffer<clouds::RESOLUTION_16_BIT> buffer;
  clouds::LoopingSamplePlayer looper;
  clouds::PitchShifter pitch_shifter;
  clouds::Diffuser diffuser;
  stmlib::Svf lp_filter[2];
  stmlib::Svf hp_filter[2];
  stmlib::Svf fb_filter[2];

  clouds::FloatFrame in_blk[kSubBlock];
  clouds::FloatFrame out_blk[kSubBlock];
  clouds::FloatFrame fb_blk[kSubBlock];
  size_t blk_pos;
  float freeze_lp;
  float viz_play01;
  float viz_loop_len01;

  int16_t tail_buf[kCrossFadeSize + 4];
  uint16_t ps_buf[4096];
  float diff_buf[2048];
  // Followed in workspace by int16_t audio_mem[audio_samples]
  int32_t audio_samples;
  float inv_audio_samples;
};

static CW_MINSIZE void loop_init(void *base, size_t bytes) {
  LoopState *st = new (base) LoopState();
  st->hdr.magic = kCloudyMagic;
  st->hdr.mode = CLOUDY_MODE_LOOP;
  st->blk_pos = 0;
  st->freeze_lp = 0.0f;
  st->viz_play01 = 0.0f;
  st->viz_loop_len01 = 0.25f;

  uintptr_t audio_addr = align8(reinterpret_cast<uintptr_t>(st) + sizeof(LoopState));
  uintptr_t end_addr = reinterpret_cast<uintptr_t>(base) + bytes;
  int32_t n_samples = audio_addr < end_addr ? static_cast<int32_t>((end_addr - audio_addr) / sizeof(int16_t)) : 0;
  if (n_samples > 66000) n_samples = 66000;
  st->audio_samples = n_samples;
  st->inv_audio_samples = n_samples > 0 ? (1.0f / static_cast<float>(n_samples)) : 0.0f;

  std::memset(st->in_blk, 0, sizeof(st->in_blk));
  std::memset(st->out_blk, 0, sizeof(st->out_blk));
  std::memset(st->fb_blk, 0, sizeof(st->fb_blk));
  std::memset(st->tail_buf, 0, sizeof(st->tail_buf));
  std::memset(st->ps_buf, 0, sizeof(st->ps_buf));
  std::memset(st->diff_buf, 0, sizeof(st->diff_buf));

  st->buffer.Init(reinterpret_cast<void *>(audio_addr), n_samples, st->tail_buf);
  st->looper.Init(1);
  st->pitch_shifter.Init(st->ps_buf);
  st->diffuser.Init(st->diff_buf);
  for (int i = 0; i < 2; ++i) {
    st->lp_filter[i].Init();
    st->hp_filter[i].Init();
    st->fb_filter[i].Init();
  }
}

static void loop_render_block(LoopState *__restrict st, const cloudy_params_t *__restrict p) {
  clouds::Parameters params;
  std::memset(&params, 0, sizeof(params));
  params.position = p->position;
  params.size = p->size;
  params.pitch = p->pitch_st;
  params.texture = p->texture;
  params.feedback = p->k3;
  params.freeze = p->freeze != 0;

  ONE_POLE(st->freeze_lp, params.freeze ? 1.0f : 0.0f, 0.015f);
  float fb = params.feedback * 0.94f;
  float fb_gain = fb * (1.0f - st->freeze_lp);
  if (fb_gain > 0.002f) {
    float hp_cut = (25.0f + 90.0f * fb * fb) * (1.0f / 44100.0f);
    st->fb_filter[0].set_f_q<stmlib::FREQUENCY_FAST>(hp_cut, 1.0f);
    st->fb_filter[0].Process<stmlib::FILTER_MODE_HIGH_PASS>(&st->fb_blk[0].l, &st->fb_blk[0].l, kSubBlock, 2);
    for (size_t i = 0; i < kSubBlock; ++i) {
      float x = st->in_blk[i].l;
      x += fb_gain * (cloudy_soft_limit(fb_gain * 1.4f * st->fb_blk[i].l + x) - x);
      st->in_blk[i].l = x;
    }
  }

  if (p->lofi) apply_lofi_crunch(st->in_blk, kSubBlock);
  st->buffer.WriteFade(&st->in_blk[0].l, kSubBlock, 2, !params.freeze);
  st->looper.Play(&st->buffer, params, &st->out_blk[0].l, kSubBlock);

  // When live, Clouds applies PitchShifter in the wet/feedback loop (skipped if pitch == 0 for crisp delay).
  if (!params.freeze && (params.pitch > 0.05f || params.pitch < -0.05f)) {
    st->pitch_shifter.set_ratio(stmlib::SemitonesToRatio(params.pitch));
    st->pitch_shifter.set_size(params.size);
    st->pitch_shifter.Process(st->out_blk, kSubBlock);
  }

  apply_tone_and_diffuser(st->diffuser, st->lp_filter, st->hp_filter, st->out_blk, kSubBlock,
                          params.texture, fb, p->smear, p->stereo);
  cloudy_finish_out(st->out_blk, st->fb_blk, kSubBlock);

  // Update lightweight playhead/loop telemetry for UI.
  float d = params.size;
  st->viz_loop_len01 = 0.01f + 0.99f * d * d * d;
  float head01 = st->buffer.size() > 0 ? static_cast<float>(st->buffer.head()) * st->inv_audio_samples : 0.0f;
  float p01 = head01 - params.position;
  if (p01 < 0.0f) p01 += 1.0f;
  st->viz_play01 = p01;
}

}  // namespace

extern "C" void lut_ram_init(void);

extern "C" CW_MINSIZE void cloudy_fx_init(void *workspace, size_t workspace_bytes, int mode) {
  lut_ram_init();
  uintptr_t raw = reinterpret_cast<uintptr_t>(workspace);
  uintptr_t aligned = align8(raw);
  size_t avail = workspace_bytes - (aligned - raw);
  void *base = reinterpret_cast<void *>(aligned);

  switch (mode) {
    case CLOUDY_MODE_STRETCH:
      stretch_init(base, avail);
      break;
    case CLOUDY_MODE_LOOP:
      loop_init(base, avail);
      break;
    default:
      break;
  }
}

extern "C" void cloudy_fx_process(void *workspace, const cloudy_params_t *p, float in, float *out_l, float *out_r) {
  cloudy_fx_process_block(workspace, p, &in, out_l, out_r, 1u);
}

extern "C" CW_MINSIZE void cloudy_fx_process_block(void *workspace, const cloudy_params_t *p, const float *in,
                                        float *out_l, float *out_r, uint32_t n) {
  void *base = reinterpret_cast<void *>(align8(reinterpret_cast<uintptr_t>(workspace)));
  const CloudyHeader *hdr = static_cast<const CloudyHeader *>(base);
  if (hdr->magic != kCloudyMagic || hdr->mode != static_cast<int32_t>(p->mode)) {
    for (uint32_t i = 0; i < n; ++i) {
      out_l[i] = 0.0f;
      out_r[i] = 0.0f;
    }
    return;
  }

  switch (p->mode) {
    case CLOUDY_MODE_STRETCH: {
      StretchState *st = static_cast<StretchState *>(base);
      for (uint32_t i = 0; i < n; ++i) {
        st->in_blk[st->blk_pos].l = in[i];
        st->in_blk[st->blk_pos].r = in[i];
        out_l[i] = st->out_blk[st->blk_pos].l;
        out_r[i] = st->out_blk[st->blk_pos].r;
        if (++st->blk_pos >= kSubBlock) {
          st->blk_pos = 0;
          stretch_render_block(st, p);
        }
      }
      break;
    }
    case CLOUDY_MODE_LOOP: {
      LoopState *st = static_cast<LoopState *>(base);
      for (uint32_t i = 0; i < n; ++i) {
        st->in_blk[st->blk_pos].l = in[i];
        st->in_blk[st->blk_pos].r = in[i];
        out_l[i] = st->out_blk[st->blk_pos].l;
        out_r[i] = st->out_blk[st->blk_pos].r;
        if (++st->blk_pos >= kSubBlock) {
          st->blk_pos = 0;
          loop_render_block(st, p);
        }
      }
      break;
    }
    default:
      for (uint32_t i = 0; i < n; ++i) {
        out_l[i] = 0.0f;
        out_r[i] = 0.0f;
      }
      break;
  }
}

extern "C" CW_MINSIZE void cloudy_fx_viz(const void *workspace, int mode, cloudy_viz_t *out) {
  std::memset(out, 0, sizeof(*out));
  const void *base = reinterpret_cast<const void *>(align8(reinterpret_cast<uintptr_t>(workspace)));
  const CloudyHeader *hdr = static_cast<const CloudyHeader *>(base);
  if (hdr->magic != kCloudyMagic || hdr->mode != mode) {
    return;
  }
  out->active = 1;
  switch (mode) {
    case CLOUDY_MODE_STRETCH: {
      const StretchState *st = static_cast<const StretchState *>(base);
      int32_t sz = st->buffer.size();
      out->head01 = sz > 0 ? static_cast<float>(st->buffer.head()) / static_cast<float>(sz) : 0.0f;
      out->play01 = st->viz_play01;
      uint32_t wb = st->wave_bin;
      for (uint32_t i = 0; i < CLOUDY_WAVE_BINS; ++i) {
        out->wave[i] = st->wave_peaks[(wb + 1u + i) % CLOUDY_WAVE_BINS];
      }
      break;
    }
    case CLOUDY_MODE_LOOP: {
      const LoopState *st = static_cast<const LoopState *>(base);
      int32_t sz = st->buffer.size();
      out->head01 = sz > 0 ? static_cast<float>(st->buffer.head()) / static_cast<float>(sz) : 0.0f;
      out->play01 = st->viz_play01;
      out->loop_len01 = st->viz_loop_len01;
      break;
    }
    default:
      break;
  }
}

extern "C" CW_MINSIZE float cloudy_fx_loop_max_s(const void *workspace) {
  const void *base = reinterpret_cast<const void *>(align8(reinterpret_cast<uintptr_t>(workspace)));
  const CloudyHeader *hdr = static_cast<const CloudyHeader *>(base);
  if (hdr->magic == kCloudyMagic && hdr->mode == CLOUDY_MODE_LOOP) {
    const LoopState *st = static_cast<const LoopState *>(base);
    int32_t max_samp = st->audio_samples - 64;
    if (max_samp > 64) {
      return static_cast<float>(max_samp) * (1.0f / 44100.0f);
    }
  }
  return 37700.0f / 44100.0f;
}
