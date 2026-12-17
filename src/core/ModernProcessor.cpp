#include "camelcrusher_recalled/ModernProcessor.h"

#include <algorithm>
#include <cmath>

namespace camelcrusher_recalled {
namespace {

constexpr float kPi = 3.14159265358979323846F;
constexpr float kEpsilon = 0.000001F;

// Filter section constants.
constexpr float kMinimumCutoffHz = 80.0F;
constexpr float kCutoffSpanHz = 15920.0F;  // 80 Hz + 15920 Hz = 16 kHz
constexpr std::size_t kCutoffGlideFrames = 16;
constexpr float kHistoryLimit = 1000.0F;
constexpr float kLimiterRiseSeconds = 0.0075F;
constexpr float kLimiterFallSeconds = 0.05F;
constexpr float kLimiterRecoverySeconds = 7.5F;

constexpr float kMasterVolumeExponent = 2.737F;

float normalizedToSwitch(const float value) {
  return value >= 0.5F ? 1.0F : 0.0F;
}

float timeToCoefficient(const float milliseconds, const double sample_rate) {
  const auto seconds = std::max(milliseconds, 0.1F) / 1000.0F;
  return std::exp(-1.0F / static_cast<float>(sample_rate * seconds));
}

float dbToLinear(const float decibels) {
  return std::pow(10.0F, decibels / 20.0F);
}

float linearToDb(const float linear) {
  return 20.0F * std::log10(std::max(linear, kEpsilon));
}

float softClip(const float sample) {
  return std::tanh(sample);
}

float mix(const float dry, const float wet, const float amount) {
  return dry + (wet - dry) * amount;
}

float onePoleAlpha(const float cutoff_hz, const double sample_rate) {
  return 1.0F -
         std::exp((-2.0F * kPi * cutoff_hz) /
                  static_cast<float>(sample_rate));
}

float softKneeGainDb(const float level_db,
                     const float threshold_db,
                     const float ratio,
                     const float knee_db) {
  const auto knee_half = knee_db * 0.5F;
  if (level_db <= threshold_db - knee_half) {
    return 0.0F;
  }

  if (level_db >= threshold_db + knee_half) {
    return (threshold_db + (level_db - threshold_db) / ratio) - level_db;
  }

  const auto delta = level_db - (threshold_db - knee_half);
  const auto curve = (1.0F / ratio) - 1.0F;
  return curve * delta * delta / (2.0F * knee_db);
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

ModernProcessingControls modernProcessingControlsFromState(
    const ModernPluginState& state) {
  ModernProcessingControls controls;

  controls.distortion_enabled = normalizedToSwitch(state.state.dist_on) > 0.5F;
  controls.filter_enabled = normalizedToSwitch(state.state.mm_filter_on) > 0.5F;
  controls.compressor_enabled =
      normalizedToSwitch(state.state.compress_on) > 0.5F;
  controls.master_section_enabled =
      normalizedToSwitch(state.state.master_on) > 0.5F;
  // How the original treats Master On is not analysed yet; keep the
  // existing behaviour of passing audio through untouched.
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

  const auto compressor_amount =
      clampModernNormalizedValue(state.state.compress_amount);
  const auto compressor_mode =
      clampModernNormalizedValue(state.state.compress_mode);
  controls.compressor_phat_enabled =
      normalizedToSwitch(compressor_mode) > 0.5F;

  const auto threshold_db =
      controls.compressor_phat_enabled ? (-30.0F + compressor_amount * 22.0F)
                                       : (-24.0F + compressor_amount * 18.0F);
  controls.compressor_threshold = dbToLinear(threshold_db);
  controls.compressor_ratio =
      controls.compressor_phat_enabled ? (4.0F + compressor_amount * 10.0F)
                                       : (2.0F + compressor_amount * 6.0F);
  controls.compressor_attack_ms =
      controls.compressor_phat_enabled ? (1.5F + (1.0F - compressor_amount) * 6.0F)
                                       : (8.0F + (1.0F - compressor_amount) * 24.0F);
  controls.compressor_release_ms =
      controls.compressor_phat_enabled ? (70.0F + (1.0F - compressor_amount) * 120.0F)
                                       : (120.0F + (1.0F - compressor_amount) * 220.0F);
  controls.compressor_knee_db =
      controls.compressor_phat_enabled ? (6.0F + compressor_amount * 6.0F)
                                       : (9.0F + compressor_amount * 5.0F);
  controls.compressor_makeup_gain =
      dbToLinear(controls.compressor_phat_enabled ? (compressor_amount * 11.0F)
                                                  : (compressor_amount * 7.0F));
  controls.compressor_detector_blend =
      controls.compressor_phat_enabled ? 0.30F : 0.88F;
  controls.compressor_saturation =
      controls.compressor_phat_enabled ? (0.18F + compressor_amount * 0.45F)
                                       : (0.02F + compressor_amount * 0.08F);
  controls.compressor_body_amount =
      controls.compressor_phat_enabled ? (0.10F + compressor_amount * 0.55F)
                                       : 0.0F;

  controls.wet_mix = clampModernNormalizedValue(state.state.master_mix);
  controls.output_gain = crusherMasterVolumeGain(state.state.master_volume);

  return controls;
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
  limiter_envelope_ = 0.0F;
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
  const auto rise_step = 1.0F / (kLimiterRiseSeconds * rate);
  const auto fall_step = 1.0F / (kLimiterFallSeconds * rate);

  for (std::size_t frame = 0; frame < left.size(); ++frame) {
    const auto peak = std::max(std::fabs(left[frame]), std::fabs(right[frame]));

    // Envelope that falls at a fixed rate and rises by at most rise_step.
    const auto decayed = limiter_envelope_ - fall_step;
    const auto rise = std::clamp(peak - decayed, 0.0F, rise_step);
    limiter_envelope_ = std::max(decayed + rise, 0.0F);

    if (limiter_envelope_ > 1.0F) {
      const auto needed = 1.0F / limiter_envelope_;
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
// ModernProcessor

void ModernProcessor::prepare(const ModernProcessSpec& spec) {
  sample_rate_ = spec.sample_rate > 0.0 ? spec.sample_rate : 44100.0;
  channel_count_ = std::clamp<std::size_t>(spec.channel_count, 1U, 2U);
  filter_.prepare(sample_rate_);
  reset();
}

void ModernProcessor::reset() {
  filter_.reset();
  compressor_phat_state_.fill(0.0F);
  compressor_envelope_ = 0.0F;
  compressor_gain_ = 1.0F;
  has_master_values_ = false;
  last_wet_mix_ = 1.0F;
  last_output_gain_ = 1.0F;
}

void ModernProcessor::processBlock(const ModernAudioBlock block,
                                   const ModernPluginState& state) {
  const auto controls = modernProcessingControlsFromState(state);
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

    processSlice(left, right, std::span<const float>(dry_left.data(), count),
                 std::span<const float>(dry_right.data(), count), controls);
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
    for (std::size_t frame = 0; frame < count; ++frame) {
      processStereoCompressor(left[frame], right[frame], controls);
    }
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

void ModernProcessor::processStereoCompressor(
    float& left_sample,
    float& right_sample,
    const ModernProcessingControls& controls) {
  // Provisional design, not derived from the original CACompressor.
  const auto left_level = std::fabs(left_sample);
  const auto right_level = std::fabs(right_sample);
  const auto peak_level = std::max(left_level, right_level);
  const auto rms_level = std::sqrt((left_level * left_level +
                                    right_level * right_level) *
                                   0.5F);
  const auto detector_level =
      mix(peak_level, rms_level, controls.compressor_detector_blend);

  const auto attack_coeff =
      timeToCoefficient(controls.compressor_attack_ms, sample_rate_);
  const auto release_coeff =
      timeToCoefficient(controls.compressor_release_ms, sample_rate_);
  const auto envelope_coeff =
      detector_level > compressor_envelope_ ? attack_coeff : release_coeff;
  compressor_envelope_ =
      envelope_coeff * compressor_envelope_ +
      (1.0F - envelope_coeff) * detector_level;

  const auto level_db = linearToDb(compressor_envelope_);
  const auto threshold_db = linearToDb(controls.compressor_threshold);
  const auto gain_reduction_db =
      softKneeGainDb(level_db, threshold_db, controls.compressor_ratio,
                     controls.compressor_knee_db);
  const auto target_gain = dbToLinear(gain_reduction_db);

  const auto gain_coeff =
      target_gain < compressor_gain_ ? attack_coeff : release_coeff;
  compressor_gain_ = gain_coeff * compressor_gain_ +
                     (1.0F - gain_coeff) * target_gain;

  const auto applied_gain =
      compressor_gain_ * controls.compressor_makeup_gain;
  left_sample *= applied_gain;
  right_sample *= applied_gain;

  if (controls.compressor_phat_enabled) {
    const auto body_alpha =
        onePoleAlpha(180.0F + controls.compressor_body_amount * 140.0F,
                     sample_rate_);
    for (std::size_t channel = 0; channel < 2; ++channel) {
      auto& sample = channel == 0 ? left_sample : right_sample;
      auto& body_state = compressor_phat_state_[channel];
      body_state += body_alpha * (sample - body_state);
      const auto saturated = softClip(
          sample * (1.0F + controls.compressor_saturation * 5.0F) +
          body_state * controls.compressor_body_amount * 0.7F);
      sample = mix(sample, saturated,
                   0.25F + controls.compressor_saturation * 0.35F);
    }
  } else {
    const auto smoothing_mix = controls.compressor_saturation;
    left_sample = mix(left_sample, softClip(left_sample * 1.2F), smoothing_mix);
    right_sample =
        mix(right_sample, softClip(right_sample * 1.2F), smoothing_mix);
  }
}

float ModernProcessor::clampAudioSample(const float sample) {
  return std::clamp(sample, -kCrusherOutputCeiling, kCrusherOutputCeiling);
}

}  // namespace camelcrusher_recalled
