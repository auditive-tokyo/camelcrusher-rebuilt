#pragma once

#include "camelcrusher_recalled/ModernPluginModel.h"

#include <array>
#include <cstddef>
#include <span>

namespace camelcrusher_recalled {

// Static curves of the crusher. They are pure functions so that tests can
// check them against the documented behaviour of the original plug-in.
//
// Mechanical distortion: gain of 1 + 10 * amount, linear up to 0.75 and a
// much flatter straight line above it, so that +-1 still maps to +-1.
float crusherMechanicalShape(float sample, float amount);
// Tube distortion: gain of 1 + 4 * amount, linear up to 0.6 and a parabolic
// knee above it that reaches +-1 at an input of +-1. Inputs beyond +-1 fold
// back towards zero; there is no clamp.
float crusherTubeShape(float sample, float amount);
// Filter cutoff knob (0..1) to Hertz: 80 Hz .. 16 kHz on a -log10(1 - x)
// law, so the middle of the knob sits near 1.3 kHz.
float crusherFilterCutoffHz(float normalized_cutoff);
// Filter resonance knob (0..1) to the biquad Q (1..7).
float crusherFilterQ(float normalized_resonance);
// Master volume knob (0..1) to a linear gain: value^2.737.
float crusherMasterVolumeGain(float normalized_volume);
// Compressor: gain that brings a detected level (already multiplied by the
// input gain) onto the limiter curve. Levels up to 0.31 keep a gain of 1;
// above, a parabolic knee reaches 1.0 at `input_gain` (a full-scale input)
// and folds back beyond it, so very hot levels get a negative gain. The
// compressor only ever lowers its gain, so results above 1 have no effect.
float crusherCompressorCurveGain(float level, float input_gain);

// Amplitude of the final hard clip applied to every output sample.
inline constexpr float kCrusherOutputCeiling = 0.9999F;
// The processor works through the host buffer in slices of this many frames.
inline constexpr std::size_t kCrusherSliceFrames = 64;

struct ModernProcessingControls {
  bool global_bypass = false;
  bool distortion_enabled = false;
  bool filter_enabled = false;
  bool compressor_enabled = false;
  bool master_section_enabled = false;
  bool compressor_phat_enabled = false;

  float distortion_mechanical_amount = 0.0F;
  float distortion_tube_amount = 0.0F;
  float filter_cutoff_normalized = 1.0F;
  float filter_cutoff_hz = 16000.0F;
  float filter_resonance = 0.0F;

  // Compressor amount, capped at 0.99 (input gain up to 100x).
  float compressor_amount = 0.0F;

  float wet_mix = 1.0F;
  float output_gain = 1.0F;
};

struct ModernProcessSpec {
  double sample_rate = 44100.0;
  std::size_t max_block_size = 0;
  std::size_t channel_count = 2;
};

struct ModernAudioBlock {
  std::span<float> left;
  std::span<float> right;
};

ModernProcessingControls modernProcessingControlsFromState(
    const ModernPluginState& state);

// Peak envelope with linear slopes: it falls by a fixed step per frame and
// rises by at most another.
struct CrusherSlewEnvelope {
  void setTimes(double sample_rate, float rise_seconds, float fall_seconds);
  float process(float level);

  float value = 0.0F;
  float rise_step = 0.0F;
  float fall_step = 0.0F;
};

// Parameter smoothing of the original: when the target changes, the value
// moves to it in a straight line over 10 ms. It only moves when advanced,
// and each advance returns the value at the end of the advanced span.
class CrusherParameterRamp {
 public:
  void prepare(double sample_rate);
  // Jumps straight to `value`, with no ramp.
  void snap(float value);
  // Starts a new ramp from the current value, unless `target` is the
  // current target already.
  void setTarget(float target);
  float advance(std::size_t frames);
  float value() const { return value_; }

 private:
  std::size_t length_ = 441;
  std::size_t elapsed_ = 0;
  float start_ = 0.0F;
  float target_ = 0.0F;
  float value_ = 0.0F;
};

// Stereo resonant low-pass used by the filter section: a second-order
// cookbook low-pass, the cutoff glided in 16-frame steps, followed by a slow
// safety limiter that only acts when the resonance pushes the output past 1.
class CrusherLowpassFilter {
 public:
  void prepare(double sample_rate);
  void reset();
  void process(std::span<float> left,
               std::span<float> right,
               float normalized_cutoff,
               float normalized_resonance);

 private:
  struct Channel {
    float input_1 = 0.0F;
    float input_2 = 0.0F;
    float output_1 = 0.0F;
    float output_2 = 0.0F;
  };

  void updateCoefficients(float normalized_cutoff, float normalized_resonance);
  void filterRun(std::span<float> samples, Channel& channel) const;
  static void guardChannel(Channel& channel);
  void limit(std::span<float> left, std::span<float> right);

  double sample_rate_ = 44100.0;
  bool has_parameters_ = false;
  float cutoff_ = 0.0F;
  float resonance_ = 0.0F;

  float b0_ = 1.0F;
  float b1_ = 0.0F;
  float b2_ = 0.0F;
  float a1_ = 0.0F;
  float a2_ = 0.0F;
  std::array<Channel, 2> channels_{};

  CrusherSlewEnvelope limiter_envelope_;
  float limiter_gain_ = 1.0F;
  float limiter_recovery_ = 0.0F;
};

// Stereo-linked compressor: a large input gain (1 / (1 - amount)) into a
// parabolic limiter that releases within 0.25 ms. Without Phat the detector
// follows a 30 ms / 80 ms envelope; with Phat it reacts to every frame, which
// makes it behave like a soft clipper.
class CrusherCompressor {
 public:
  void prepare(double sample_rate);
  void reset();
  void process(std::span<float> left,
               std::span<float> right,
               float amount,
               bool phat);

 private:
  double sample_rate_ = 44100.0;
  CrusherSlewEnvelope envelope_;
  float applied_amount_ = 0.0F;
  float gain_ = 1.0F;
  float recovery_ = 0.0F;
};

class ModernProcessor {
 public:
  void prepare(const ModernProcessSpec& spec);
  void reset();
  void processBlock(ModernAudioBlock block, const ModernPluginState& state);

 private:
  void processSlice(std::span<float> left,
                    std::span<float> right,
                    std::span<const float> dry_left,
                    std::span<const float> dry_right,
                    const ModernProcessingControls& controls);
  void setRampTargets(const ModernPluginState& state,
                      const ModernProcessingControls& controls);
  ModernProcessingControls advanceRamps(const ModernProcessingControls& controls,
                                        std::size_t frames);
  static float clampAudioSample(float sample);

  double sample_rate_ = 44100.0;
  std::size_t channel_count_ = 2;
  CrusherLowpassFilter filter_;
  CrusherCompressor compressor_;
  // Smoothed knobs. Mech and Tube are not smoothed: the original advances
  // their ramp by the whole host buffer before processing it, so with usual
  // buffer sizes they reach the new value at once.
  bool has_ramp_values_ = false;
  CrusherParameterRamp cutoff_ramp_;
  CrusherParameterRamp resonance_ramp_;
  CrusherParameterRamp amount_ramp_;
  CrusherParameterRamp mix_ramp_;
  CrusherParameterRamp volume_ramp_;
  bool has_master_values_ = false;
  float last_wet_mix_ = 1.0F;
  float last_output_gain_ = 1.0F;
};

}  // namespace camelcrusher_recalled
