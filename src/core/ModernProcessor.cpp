#include "camelcrusher_recalled/ModernProcessor.h"

#include <algorithm>
#include <cmath>

namespace camelcrusher_recalled {
namespace {

// Filter section constants.
constexpr float kMinimumCutoffHz = 80.0F;
constexpr float kCutoffSpanHz = 15920.0F;  // 80 Hz + 15920 Hz = 16 kHz
constexpr std::size_t kCutoffGlideFrames = 16;
constexpr float kHistoryLimit = 1000.0F;
constexpr float kLimiterRiseSeconds = 0.0075F;
constexpr float kLimiterFallSeconds = 0.05F;
constexpr float kLimiterRecoverySeconds = 7.5F;

// Compressor constants.
constexpr float kCompressorMaximumAmount = 0.99F;
constexpr float kCompressorKnee = 0.31F;
constexpr float kCompressorRiseSeconds = 0.03F;
constexpr float kCompressorFallSeconds = 0.08F;
constexpr float kCompressorRecoverySeconds = 0.00025F;

constexpr float kMasterVolumeExponent = 2.737F;

constexpr float kParameterRampSeconds = 0.01F;

float normalizedToSwitch(const float value) {
  return value >= 0.5F ? 1.0F : 0.0F;
}

float mix(const float dry, const float wet, const float amount) {
  return dry + (wet - dry) * amount;
}

float flushDenormal(const float value) {
  return std::fpclassify(value) == FP_SUBNORMAL ? 0.0F : value;
}

// Highest cutoff the filter accepts: one hundredth of a semitone below
// Nyquist.
float maximumCutoffHz(const double sample_rate) {
  return static_cast<float>(sample_rate * 0.5 *
                            std::pow(2.0, -0.01 / 12.0));
}

}  // namespace

float crusherMechanicalShape(const float sample, const float amount) {
  constexpr float knee = 0.75F;
  const auto gain = 1.0F + 10.0F * amount;
  const auto driven = sample * gain;
  const auto magnitude = std::fabs(driven);
  if (magnitude <= knee) {
    return driven;
  }
  // Above the knee the line is flattened so that an input of 1 (driven to
  // `gain`) lands exactly on 1.
  const auto slope = (1.0F - knee) / (gain - knee);
  return std::copysign(knee + (magnitude - knee) * slope, driven);
}

float crusherTubeShape(const float sample, const float amount) {
  constexpr float knee = 0.6F;
  const auto gain = 1.0F + 4.0F * amount;
  const auto driven = sample * gain;
  const auto magnitude = std::fabs(driven);
  if (magnitude <= knee) {
    return driven;
  }
  // Position between the knee and the driven full-scale point (u = 1). The
  // parabola peaks at u = 1, so larger inputs come back down.
  const auto position = (magnitude - knee) / (gain - knee);
  const auto bend = position * (2.0F - position);
  return std::copysign(knee + (1.0F - knee) * bend, driven);
}

float crusherFilterCutoffHz(const float normalized_cutoff) {
  if (!(normalized_cutoff > 0.0F)) {
    return kMinimumCutoffHz;
  }
  if (normalized_cutoff >= 1.0F) {
    return kMinimumCutoffHz + kCutoffSpanHz;
  }
  const auto position =
      -0.25 * std::log10(1.0 - static_cast<double>(normalized_cutoff));
  if (position > 1.0) {
    return kMinimumCutoffHz + kCutoffSpanHz;
  }
  if (position < 1.0e-7) {
    return kMinimumCutoffHz;
  }
  return static_cast<float>(kMinimumCutoffHz + kCutoffSpanHz * position);
}

float crusherFilterQ(const float normalized_resonance) {
  return 1.0F + 6.0F * normalized_resonance;
}

float crusherMasterVolumeGain(const float normalized_volume) {
  return std::pow(clampModernNormalizedValue(normalized_volume),
                  kMasterVolumeExponent);
}

float crusherCompressorCurveGain(const float level, const float input_gain) {
  if (!(level > kCompressorKnee)) {
    return 1.0F;
  }
  // Same parabolic shape as the tube curve: position 0 at the knee, 1 at a
  // full-scale input. Past 1 the parabola turns down again.
  const auto position = (level - kCompressorKnee) / (input_gain - kCompressorKnee);
  const auto bend = position * (2.0F - position);
  const auto target_level = kCompressorKnee + (1.0F - kCompressorKnee) * bend;
  return target_level / level;
}

ModernProcessingControls modernProcessingControlsFromState(
    const ModernPluginState& state) {
  ModernProcessingControls controls;

  controls.distortion_enabled = normalizedToSwitch(state.state.dist_on) > 0.5F;
  controls.filter_enabled = normalizedToSwitch(state.state.mm_filter_on) > 0.5F;
  controls.compressor_enabled =
      normalizedToSwitch(state.state.compress_on) > 0.5F;
  controls.master_section_enabled =
      normalizedToSwitch(state.state.master_on) > 0.5F;
  // As in the original, Master On off is a full bypass: nothing is processed
  // and the input passes through untouched, so all DSP state stays frozen.
  controls.global_bypass = !controls.master_section_enabled;

  controls.distortion_mechanical_amount =
      clampModernNormalizedValue(state.state.dist_mech);
  controls.distortion_tube_amount =
      clampModernNormalizedValue(state.state.dist_tube);

  controls.filter_cutoff_normalized =
      clampModernNormalizedValue(state.state.mm_filter_cutoff);
  controls.filter_cutoff_hz =
      crusherFilterCutoffHz(controls.filter_cutoff_normalized);
  controls.filter_resonance =
      clampModernNormalizedValue(state.state.mm_filter_res);

  controls.compressor_amount =
      kCompressorMaximumAmount *
      clampModernNormalizedValue(state.state.compress_amount);
  controls.compressor_phat_enabled =
      normalizedToSwitch(clampModernNormalizedValue(state.state.compress_mode)) >
      0.5F;

  controls.wet_mix = clampModernNormalizedValue(state.state.master_mix);
  controls.output_gain = crusherMasterVolumeGain(state.state.master_volume);

  return controls;
}

// ---------------------------------------------------------------------------
// CrusherSlewEnvelope

void CrusherSlewEnvelope::setTimes(const double sample_rate,
                                   const float rise_seconds,
                                   const float fall_seconds) {
  const auto rate = static_cast<float>(sample_rate);
  rise_step = 1.0F / (rise_seconds * rate);
  fall_step = 1.0F / (fall_seconds * rate);
  value = 0.0F;
}

float CrusherSlewEnvelope::process(const float level) {
  const auto decayed = value - fall_step;
  const auto rise = std::clamp(level - decayed, 0.0F, rise_step);
  value = std::max(decayed + rise, 0.0F);
  return value;
}

// ---------------------------------------------------------------------------
// CrusherParameterRamp

void CrusherParameterRamp::prepare(const double sample_rate) {
  // Computed in float and truncated, as in the original: 441 frames at
  // 44.1 kHz, 480 at 48 kHz.
  const auto frames = static_cast<std::size_t>(
      static_cast<float>(sample_rate) * kParameterRampSeconds);
  length_ = std::max<std::size_t>(frames, 1U);
  snap(value_);
}

void CrusherParameterRamp::snap(const float value) {
  start_ = value;
  target_ = value;
  value_ = value;
  elapsed_ = length_;
}

void CrusherParameterRamp::setTarget(const float target) {
  if (target == target_) {
    return;
  }
  start_ = value_;
  target_ = target;
  elapsed_ = 0;
}

float CrusherParameterRamp::advance(const std::size_t frames) {
  elapsed_ = std::min(elapsed_ + frames, length_);
  const auto position =
      static_cast<float>(elapsed_) / static_cast<float>(length_);
  value_ = start_ + (target_ - start_) * position;
  return value_;
}

// ---------------------------------------------------------------------------
// CrusherLowpassFilter

void CrusherLowpassFilter::prepare(const double sample_rate) {
  sample_rate_ = sample_rate > 0.0 ? sample_rate : 44100.0;
  reset();
}

void CrusherLowpassFilter::reset() {
  channels_ = {};
  has_parameters_ = false;
  limiter_envelope_.setTimes(sample_rate_, kLimiterRiseSeconds,
                             kLimiterFallSeconds);
  limiter_gain_ = 1.0F;
  limiter_recovery_ = 0.0F;
}

void CrusherLowpassFilter::updateCoefficients(
    const float normalized_cutoff,
    const float normalized_resonance) {
  const auto cutoff_hz = std::min(crusherFilterCutoffHz(normalized_cutoff),
                                  maximumCutoffHz(sample_rate_));
  const auto q = static_cast<double>(crusherFilterQ(normalized_resonance));

  // Second-order low-pass from the Audio EQ Cookbook, computed in double.
  const auto omega = 2.0 * 3.141592653589793 * cutoff_hz / sample_rate_;
  const auto cosine = std::cos(omega);
  const auto alpha = std::sin(omega) / (2.0 * q);
  const auto norm = 1.0 / (1.0 + alpha);
  const auto feed = (1.0 - cosine) * norm;

  b0_ = flushDenormal(static_cast<float>(feed * 0.5));
  b1_ = flushDenormal(static_cast<float>(feed));
  b2_ = b0_;
  a1_ = flushDenormal(static_cast<float>(-2.0 * cosine * norm));
  a2_ = flushDenormal(static_cast<float>((1.0 - alpha) * norm));
}

void CrusherLowpassFilter::filterRun(std::span<float> samples,
                                     Channel& channel) const {
  for (auto& sample : samples) {
    const auto input = sample;
    const auto output = b0_ * input + b1_ * channel.input_1 +
                        b2_ * channel.input_2 - a1_ * channel.output_1 -
                        a2_ * channel.output_2;
    channel.input_2 = channel.input_1;
    channel.input_1 = input;
    channel.output_2 = channel.output_1;
    channel.output_1 = output;
    sample = output;
  }
}

void CrusherLowpassFilter::guardChannel(Channel& channel) {
  // Drop the feedback history when it has run away or gone subnormal.
  const auto runaway = [](const float value) {
    return std::fabs(value) > kHistoryLimit ||
           std::fpclassify(value) == FP_SUBNORMAL;
  };
  if (runaway(channel.output_1) || runaway(channel.output_2)) {
    channel.output_1 = 0.0F;
    channel.output_2 = 0.0F;
  }
}

void CrusherLowpassFilter::limit(std::span<float> left,
                                 std::span<float> right) {
  const auto rate = static_cast<float>(sample_rate_);

  for (std::size_t frame = 0; frame < left.size(); ++frame) {
    const auto peak = std::max(std::fabs(left[frame]), std::fabs(right[frame]));
    const auto envelope = limiter_envelope_.process(peak);

    if (envelope > 1.0F) {
      const auto needed = 1.0F / envelope;
      if (needed < limiter_gain_) {
        limiter_gain_ = needed;
        limiter_recovery_ =
            (1.0F - needed) / (kLimiterRecoverySeconds * rate);
      }
    }

    if (limiter_gain_ < 1.0F) {
      left[frame] *= limiter_gain_;
      right[frame] *= limiter_gain_;
      limiter_gain_ = std::min(limiter_gain_ + limiter_recovery_, 1.0F);
    }
  }
}

void CrusherLowpassFilter::process(std::span<float> left,
                                   std::span<float> right,
                                   const float normalized_cutoff,
                                   const float normalized_resonance) {
  const auto frames = std::min(left.size(), right.size());
  if (frames == 0) {
    return;
  }

  if (!has_parameters_) {
    cutoff_ = normalized_cutoff;
    resonance_ = normalized_resonance;
    updateCoefficients(cutoff_, resonance_);
    has_parameters_ = true;
  } else if (normalized_resonance != resonance_) {
    // Resonance switches at once; the cutoff keeps its current position.
    resonance_ = normalized_resonance;
    updateCoefficients(cutoff_, resonance_);
  }

  // A cutoff change glides linearly across this call. Coefficients are
  // refreshed after every 16 frames, so the first 16 still use the old value.
  const auto gliding = normalized_cutoff != cutoff_;
  const auto glide_per_frame =
      gliding ? (normalized_cutoff - cutoff_) / static_cast<float>(frames)
              : 0.0F;

  for (std::size_t start = 0; start < frames; start += kCutoffGlideFrames) {
    const auto count = std::min(kCutoffGlideFrames, frames - start);
    filterRun(left.subspan(start, count), channels_[0]);
    filterRun(right.subspan(start, count), channels_[1]);
    if (gliding) {
      cutoff_ += glide_per_frame * static_cast<float>(count);
      updateCoefficients(cutoff_, resonance_);
    }
  }
  if (gliding) {
    cutoff_ = normalized_cutoff;
  }

  guardChannel(channels_[0]);
  guardChannel(channels_[1]);

  limit(left.first(frames), right.first(frames));
}

// ---------------------------------------------------------------------------
// CrusherCompressor

void CrusherCompressor::prepare(const double sample_rate) {
  sample_rate_ = sample_rate > 0.0 ? sample_rate : 44100.0;
  reset();
}

void CrusherCompressor::reset() {
  envelope_.setTimes(sample_rate_, kCompressorRiseSeconds,
                     kCompressorFallSeconds);
  applied_amount_ = 0.0F;
  gain_ = 1.0F;
  recovery_ = 0.0F;
}

void CrusherCompressor::process(std::span<float> left,
                                std::span<float> right,
                                const float amount,
                                const bool phat) {
  // The input gain comes from the amount of the previous call, so an amount
  // change is heard one call (one 64-frame slice) later.
  const auto input_gain = 1.0F / (1.0F - applied_amount_);
  const auto rate = static_cast<float>(sample_rate_);
  const auto frames = std::min(left.size(), right.size());

  for (std::size_t frame = 0; frame < frames; ++frame) {
    auto level = std::max(std::fabs(left[frame]), std::fabs(right[frame]));
    if (!phat) {
      level = envelope_.process(level);
    }

    auto out_left = left[frame] * input_gain;
    auto out_right = right[frame] * input_gain;
    level *= input_gain;

    if (level > kCompressorKnee) {
      const auto target = crusherCompressorCurveGain(level, input_gain);
      if (target < gain_) {
        // Attack is immediate; the gain then climbs back to 1 in a straight
        // line over 0.25 ms.
        gain_ = target;
        recovery_ = (1.0F - target) / (kCompressorRecoverySeconds * rate);
      }
    }

    if (gain_ < 1.0F) {
      out_left *= gain_;
      out_right *= gain_;
      gain_ = std::min(gain_ + recovery_, 1.0F);
    }

    left[frame] = out_left;
    right[frame] = out_right;
  }

  applied_amount_ = std::min(amount, kCompressorMaximumAmount);
}

// ---------------------------------------------------------------------------
// ModernProcessor

void ModernProcessor::prepare(const ModernProcessSpec& spec) {
  sample_rate_ = spec.sample_rate > 0.0 ? spec.sample_rate : 44100.0;
  channel_count_ = std::clamp<std::size_t>(spec.channel_count, 1U, 2U);
  filter_.prepare(sample_rate_);
  compressor_.prepare(sample_rate_);
  for (auto* ramp : {&cutoff_ramp_, &resonance_ramp_, &amount_ramp_,
                     &mix_ramp_, &volume_ramp_}) {
    ramp->prepare(sample_rate_);
  }
  reset();
}

void ModernProcessor::reset() {
  filter_.reset();
  compressor_.reset();
  has_master_values_ = false;
  last_wet_mix_ = 1.0F;
  last_output_gain_ = 1.0F;
  has_ramp_values_ = false;
}

void ModernProcessor::setRampTargets(const ModernPluginState& state,
                                     const ModernProcessingControls& controls) {
  const auto amount = kCompressorMaximumAmount *
    clampModernNormalizedValue(state.state.compress_amount);
  const auto volume = clampModernNormalizedValue(state.state.master_volume);
  if (!has_ramp_values_) {
    // After a reset the knobs start where they are, without a ramp.
    cutoff_ramp_.snap(controls.filter_cutoff_normalized);
    resonance_ramp_.snap(controls.filter_resonance);
    amount_ramp_.snap(amount);
    mix_ramp_.snap(controls.wet_mix);
    volume_ramp_.snap(volume);
    has_ramp_values_ = true;
    return;
  }
  cutoff_ramp_.setTarget(controls.filter_cutoff_normalized);
  resonance_ramp_.setTarget(controls.filter_resonance);
  amount_ramp_.setTarget(amount);
  mix_ramp_.setTarget(controls.wet_mix);
  volume_ramp_.setTarget(volume);
}

ModernProcessingControls ModernProcessor::advanceRamps(
    const ModernProcessingControls& controls,
    const std::size_t frames) {
  // As in the original, a ramp only moves while its section is on. A knob
  // turned while the section is off finishes its ramp once it is back on.
  auto smoothed = controls;
  if (controls.filter_enabled) {
    smoothed.filter_cutoff_normalized = cutoff_ramp_.advance(frames);
    smoothed.filter_cutoff_hz =
        crusherFilterCutoffHz(smoothed.filter_cutoff_normalized);
    smoothed.filter_resonance = resonance_ramp_.advance(frames);
  }
  if (controls.compressor_enabled) {
    smoothed.compressor_amount =
        std::min(amount_ramp_.advance(frames), kCompressorMaximumAmount);
  }
  smoothed.wet_mix = mix_ramp_.advance(frames);
  smoothed.output_gain = crusherMasterVolumeGain(volume_ramp_.advance(frames));
  return smoothed;
}

void ModernProcessor::processBlock(const ModernAudioBlock block,
                                   const ModernPluginState& state) {
  const auto controls = modernProcessingControlsFromState(state);
  // Knob changes are taken in even while bypassed, as the host sets them.
  setRampTargets(state, controls);
  if (controls.global_bypass) {
    return;
  }

  const auto has_stereo_right = !block.right.empty() && channel_count_ > 1U;
  const auto frame_count = has_stereo_right
                               ? std::min(block.left.size(), block.right.size())
                               : block.left.size();

  std::array<float, kCrusherSliceFrames> dry_left{};
  std::array<float, kCrusherSliceFrames> dry_right{};
  std::array<float, kCrusherSliceFrames> mono_right{};

  for (std::size_t start = 0; start < frame_count;
       start += kCrusherSliceFrames) {
    const auto count = std::min(kCrusherSliceFrames, frame_count - start);
    auto left = block.left.subspan(start, count);
    // Without a usable right channel the left signal is processed twice and
    // the copy is discarded, so mono keeps the same stereo-linked behaviour.
    auto right = has_stereo_right
                     ? block.right.subspan(start, count)
                     : std::span<float>(mono_right.data(), count);
    if (!has_stereo_right) {
      std::copy(left.begin(), left.end(), right.begin());
    }

    std::copy(left.begin(), left.end(), dry_left.begin());
    std::copy(right.begin(), right.end(), dry_right.begin());

    // Each slice uses the smoothed values reached at its end.
    processSlice(left, right, std::span<const float>(dry_left.data(), count),
                 std::span<const float>(dry_right.data(), count),
                 advanceRamps(controls, count));
  }
}

void ModernProcessor::processSlice(std::span<float> left,
                                   std::span<float> right,
                                   std::span<const float> dry_left,
                                   std::span<const float> dry_right,
                                   const ModernProcessingControls& controls) {
  const auto count = left.size();

  // Order of the original: Mech -> filter -> Tube -> compressor -> mix.
  if (controls.distortion_enabled &&
      controls.distortion_mechanical_amount > 0.0F) {
    for (std::size_t frame = 0; frame < count; ++frame) {
      left[frame] = crusherMechanicalShape(
          left[frame], controls.distortion_mechanical_amount);
      right[frame] = crusherMechanicalShape(
          right[frame], controls.distortion_mechanical_amount);
    }
  }

  if (controls.filter_enabled) {
    filter_.process(left, right, controls.filter_cutoff_normalized,
                    controls.filter_resonance);
  }

  if (controls.distortion_enabled && controls.distortion_tube_amount > 0.0F) {
    for (std::size_t frame = 0; frame < count; ++frame) {
      left[frame] =
          crusherTubeShape(left[frame], controls.distortion_tube_amount);
      right[frame] =
          crusherTubeShape(right[frame], controls.distortion_tube_amount);
    }
  }

  if (controls.compressor_enabled) {
    compressor_.process(left, right, controls.compressor_amount,
                        controls.compressor_phat_enabled);
  }

  // Mix and volume move in a straight line from the previous slice's values
  // to the current ones, one step per frame.
  if (!has_master_values_) {
    last_wet_mix_ = controls.wet_mix;
    last_output_gain_ = controls.output_gain;
    has_master_values_ = true;
  }
  const auto mix_step =
      (controls.wet_mix - last_wet_mix_) / static_cast<float>(count);
  const auto gain_step =
      (controls.output_gain - last_output_gain_) / static_cast<float>(count);
  auto wet_mix = last_wet_mix_;
  auto output_gain = last_output_gain_;

  for (std::size_t frame = 0; frame < count; ++frame) {
    left[frame] = clampAudioSample(
        mix(dry_left[frame], left[frame], wet_mix) * output_gain);
    right[frame] = clampAudioSample(
        mix(dry_right[frame], right[frame], wet_mix) * output_gain);
    wet_mix += mix_step;
    output_gain += gain_step;
  }

  last_wet_mix_ = controls.wet_mix;
  last_output_gain_ = controls.output_gain;
}

float ModernProcessor::clampAudioSample(const float sample) {
  return std::clamp(sample, -kCrusherOutputCeiling, kCrusherOutputCeiling);
}

}  // namespace camelcrusher_recalled
