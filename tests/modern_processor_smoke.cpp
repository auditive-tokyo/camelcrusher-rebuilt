#include "camelcrusher_recalled/LegacyChunk.h"
#include "camelcrusher_recalled/LegacyImport.h"
#include "camelcrusher_recalled/ModernPluginModel.h"
#include "camelcrusher_recalled/ModernProcessor.h"
#include "camelcrusher_recalled/ModernRuntime.h"

#include <algorithm>
#include "TestSupport.h"
#include <cmath>
#include <iostream>
#include <vector>

namespace {

using camelcrusher_recalled::decodeLegacyChunk;
using camelcrusher_recalled::encodeLegacyChunk;
using camelcrusher_recalled::importLegacyState;
using camelcrusher_recalled::makeDefaultModernPluginState;
using camelcrusher_recalled::modernPluginStateFromLegacyImport;
using camelcrusher_recalled::modernProcessingControlsFromState;
using camelcrusher_recalled::ModernAudioBlock;
using camelcrusher_recalled::ModernPluginState;
using camelcrusher_recalled::ModernProcessSpec;
using camelcrusher_recalled::ModernProcessor;
using camelcrusher_recalled::LegacyChunk;
using camelcrusher_recalled::LegacyProgram;

LegacyProgram makeProgram(const std::string& name, const float seed) {
  LegacyProgram program;
  program.record_marker = 1.0F;
  program.name = name;
  for (std::size_t index = 0; index < program.parameter_values.size(); ++index) {
    program.parameter_values[index] =
        seed + static_cast<float>(index) * 0.03125F;
  }
  return program;
}

bool nearlyEqual(const float left, const float right, const float epsilon = 0.000001F) {
  return std::fabs(left - right) < epsilon;
}

float peakMagnitude(const std::vector<float>& samples) {
  float peak = 0.0F;
  for (const auto sample : samples) {
    peak = std::max(peak, std::fabs(sample));
  }
  return peak;
}

float sumAbsoluteDifference(const std::vector<float>& left,
                            const std::vector<float>& right) {
  const auto count = std::min(left.size(), right.size());
  float total = 0.0F;
  for (std::size_t index = 0; index < count; ++index) {
    total += std::fabs(left[index] - right[index]);
  }
  return total;
}

// Static curves against values derived from the analysis notes.
void checkCurves() {
  using camelcrusher_recalled::crusherFilterCutoffHz;
  using camelcrusher_recalled::crusherFilterQ;
  using camelcrusher_recalled::crusherMasterVolumeGain;
  using camelcrusher_recalled::crusherMechanicalShape;
  using camelcrusher_recalled::crusherTubeShape;

  for (const auto amount : {0.0F, 0.3F, 1.0F}) {
    CC_CHECK(nearlyEqual(crusherMechanicalShape(1.0F, amount), 1.0F, 0.00001F));
    CC_CHECK(nearlyEqual(crusherMechanicalShape(-1.0F, amount), -1.0F, 0.00001F));
    CC_CHECK(nearlyEqual(crusherTubeShape(1.0F, amount), 1.0F, 0.00001F));
    CC_CHECK(nearlyEqual(crusherTubeShape(-1.0F, amount), -1.0F, 0.00001F));
  }
  // Mech at zero is the identity, including above full scale.
  CC_CHECK(nearlyEqual(crusherMechanicalShape(0.9F, 0.0F), 0.9F));
  CC_CHECK(nearlyEqual(crusherMechanicalShape(1.5F, 0.0F), 1.5F));
  // Mech, amount 0.5: gain 6, 0.5 -> 3 -> 0.75 + 2.25 * 0.25 / 5.25.
  CC_CHECK(nearlyEqual(crusherMechanicalShape(0.5F, 0.5F),
                       0.75F + 2.25F * 0.25F / 5.25F, 0.00001F));
  // Tube is linear up to 0.6 / gain and folds back above full scale.
  CC_CHECK(nearlyEqual(crusherTubeShape(0.1F, 1.0F), 0.5F, 0.00001F));
  CC_CHECK(nearlyEqual(crusherTubeShape(1.5F, 0.0F), 0.375F, 0.00001F));
  CC_CHECK(nearlyEqual(crusherTubeShape(-1.5F, 0.0F), -0.375F, 0.00001F));

  CC_CHECK(nearlyEqual(crusherFilterCutoffHz(0.0F), 80.0F));
  CC_CHECK(nearlyEqual(crusherFilterCutoffHz(0.5F), 1278.1F, 0.1F));
  CC_CHECK(nearlyEqual(crusherFilterCutoffHz(0.9F), 4060.0F, 0.1F));
  CC_CHECK(nearlyEqual(crusherFilterCutoffHz(0.99F), 8040.0F, 0.5F));
  CC_CHECK(nearlyEqual(crusherFilterCutoffHz(1.0F), 16000.0F));

  CC_CHECK(nearlyEqual(crusherFilterQ(0.0F), 1.0F));
  CC_CHECK(nearlyEqual(crusherFilterQ(1.0F), 7.0F));

  CC_CHECK(nearlyEqual(crusherMasterVolumeGain(1.0F), 1.0F));
  CC_CHECK(nearlyEqual(crusherMasterVolumeGain(0.0F), 0.0F));
  CC_CHECK(nearlyEqual(crusherMasterVolumeGain(0.5F), std::pow(0.5F, 2.737F), 0.00001F));
}

// Gain of the filter for a quiet sine (quiet enough that the safety limiter
// never acts, even at Q = 7).
float sineAmplitudeAfterFilter(const float frequency_hz,
                               const float normalized_cutoff,
                               const float normalized_resonance) {
  constexpr float amplitude = 0.05F;
  constexpr double sample_rate = 48000.0;
  camelcrusher_recalled::CrusherLowpassFilter filter;
  filter.prepare(sample_rate);
  std::vector<float> left(9600);
  std::vector<float> right(9600);
  for (std::size_t index = 0; index < left.size(); ++index) {
    left[index] = amplitude * std::sin(6.2831853F * frequency_hz *
                                   static_cast<float>(index) /
                                   static_cast<float>(sample_rate));
    right[index] = left[index];
  }
  for (std::size_t start = 0; start < left.size(); start += 64) {
    filter.process(std::span<float>(left).subspan(start, 64),
                   std::span<float>(right).subspan(start, 64),
                   normalized_cutoff, normalized_resonance);
  }
  // Skip the settling time.
  return peakMagnitude(std::vector<float>(left.begin() + 4800, left.end())) / amplitude;
}

void checkFilter() {
  // Cutoff 0.5 is about 1.28 kHz: low tones pass, high tones are cut.
  CC_CHECK(nearlyEqual(sineAmplitudeAfterFilter(100.0F, 0.5F, 0.0F), 1.0F, 0.02F));
  CC_CHECK(sineAmplitudeAfterFilter(8000.0F, 0.5F, 0.0F) < 0.05F);
  // Resonance 1 (Q = 7) raises a tone at the cutoff by about Q.
  const auto at_cutoff = sineAmplitudeAfterFilter(1278.1F, 0.5F, 1.0F);
  CC_CHECK(at_cutoff > 6.0F && at_cutoff < 7.5F);

  // The safety limiter: a loud resonant tone ends well below its unlimited
  // level once the envelope has passed 1.
  camelcrusher_recalled::CrusherLowpassFilter filter;
  filter.prepare(48000.0);
  std::vector<float> left(4800);
  std::vector<float> right(4800);
  for (std::size_t index = 0; index < left.size(); ++index) {
    left[index] = 0.5F * std::sin(6.2831853F * 1278.1F *
                                  static_cast<float>(index) / 48000.0F);
    right[index] = left[index];
  }
  for (std::size_t start = 0; start < left.size(); start += 64) {
    filter.process(std::span<float>(left).subspan(start, 64),
                   std::span<float>(right).subspan(start, 64), 0.5F, 1.0F);
  }
  CC_CHECK(peakMagnitude(std::vector<float>(left.end() - 480, left.end())) < 1.5F);
}

void checkCompressor() {
  using camelcrusher_recalled::crusherCompressorCurveGain;
  using camelcrusher_recalled::CrusherCompressor;

  // Static curve: unity up to the 0.31 knee, full scale lands on 1.0.
  CC_CHECK(nearlyEqual(crusherCompressorCurveGain(0.2F, 10.0F), 1.0F));
  CC_CHECK(nearlyEqual(crusherCompressorCurveGain(10.0F, 10.0F) * 10.0F, 1.0F, 0.00001F));
  CC_CHECK(nearlyEqual(crusherCompressorCurveGain(1.0F, 10.0F), 0.405F, 0.001F));
  // Far above full scale the parabola folds back to a negative gain.
  CC_CHECK(nearlyEqual(crusherCompressorCurveGain(2.0F, 1.0F) * 2.0F, -0.449F, 0.001F));

  constexpr double sample_rate = 48000.0;
  const auto run = [&](CrusherCompressor& compressor, std::vector<float>& left,
                       std::vector<float>& right, const float amount, const bool phat) {
    for (std::size_t start = 0; start < left.size(); start += 64) {
      compressor.process(std::span<float>(left).subspan(start, 64),
                         std::span<float>(right).subspan(start, 64), amount, phat);
    }
  };

  // Phat: reacts on the first frame. Amount 0.9 = input gain 10, so a 0.1
  // input sits at 0.405 straight away. The first slice only sets the amount.
  CrusherCompressor phat;
  phat.prepare(sample_rate);
  std::vector<float> warm_left(64, 0.0F);
  std::vector<float> warm_right(64, 0.0F);
  run(phat, warm_left, warm_right, 0.9F, true);
  std::vector<float> dc_left(640, 0.1F);
  std::vector<float> dc_right(640, 0.1F);
  run(phat, dc_left, dc_right, 0.9F, true);
  CC_CHECK(nearlyEqual(dc_left[0], 0.405F, 0.001F));
  CC_CHECK(nearlyEqual(dc_right[639], 0.405F, 0.001F));

  // Without Phat the detector rises over 30 ms: the onset passes at the full
  // input gain, then the level settles onto the same curve.
  CrusherCompressor smooth;
  smooth.prepare(sample_rate);
  std::vector<float> warm2_left(64, 0.0F);
  std::vector<float> warm2_right(64, 0.0F);
  run(smooth, warm2_left, warm2_right, 0.9F, false);
  std::vector<float> step_left(640, 0.1F);
  std::vector<float> step_right(640, 0.1F);
  run(smooth, step_left, step_right, 0.9F, false);
  CC_CHECK(nearlyEqual(step_left[0], 1.0F, 0.0001F));
  CC_CHECK(nearlyEqual(step_left[639], 0.405F, 0.002F));

  // The curve asks for more than unity below full scale at amount 0, but
  // the gain is never raised above 1, so the signal passes unchanged.
  CrusherCompressor unity;
  unity.prepare(sample_rate);
  std::vector<float> half_left(64, 0.5F);
  std::vector<float> half_right(64, 0.5F);
  run(unity, half_left, half_right, 0.0F, true);
  CC_CHECK(nearlyEqual(half_left[63], 0.5F));

  // The input gain follows the amount of the previous call.
  CrusherCompressor lagging;
  lagging.prepare(sample_rate);
  std::vector<float> quiet_left(64, 0.01F);
  std::vector<float> quiet_right(64, 0.01F);
  run(lagging, quiet_left, quiet_right, 0.5F, true);
  CC_CHECK(nearlyEqual(quiet_left[0], 0.01F));
  run(lagging, quiet_left, quiet_right, 0.5F, true);
  CC_CHECK(nearlyEqual(quiet_left[0], 0.02F));
}

void checkOutputStage() {
  // Every output sample is hard clipped to +-0.9999.
  ModernPluginState loud = makeDefaultModernPluginState();
  loud.state.master_on = 1.0F;
  loud.state.master_mix = 0.0F;
  loud.state.master_volume = 1.0F;
  loud.state.dist_on = 0.0F;
  loud.state.mm_filter_on = 0.0F;
  loud.state.compress_on = 0.0F;

  ModernProcessor processor;
  processor.prepare(ModernProcessSpec{.sample_rate = 48000.0, .max_block_size = 8, .channel_count = 2});
  std::vector<float> left{2.0F, -2.0F, 0.5F, -0.5F};
  std::vector<float> right{2.0F, -2.0F, 0.5F, -0.5F};
  processor.processBlock(ModernAudioBlock{.left = left, .right = right}, loud);
  CC_CHECK(nearlyEqual(left[0], 0.9999F));
  CC_CHECK(nearlyEqual(left[1], -0.9999F));
  CC_CHECK(nearlyEqual(left[2], 0.5F));
  CC_CHECK(nearlyEqual(right[3], -0.5F));

  // A volume change ramps over 10 ms (480 frames at 48 kHz). Each 64-frame
  // slice ends on the ramp's value at its end, reached in a straight line
  // from the end of the previous slice.
  ModernPluginState quiet = loud;
  quiet.state.master_volume = 0.5F;
  std::vector<float> ones_left(640, 0.5F);
  std::vector<float> ones_right(640, 0.5F);
  processor.processBlock(ModernAudioBlock{.left = ones_left, .right = ones_right}, quiet);
  const auto target = 0.5F * std::pow(0.5F, 2.737F);
  const auto first_slice_end =
      0.5F * std::pow(1.0F - 0.5F * 64.0F / 480.0F, 2.737F);
  CC_CHECK(nearlyEqual(ones_left[0], 0.5F, 0.00001F));
  CC_CHECK(ones_left[32] < 0.5F && ones_left[32] > first_slice_end);
  CC_CHECK(nearlyEqual(ones_left[64], first_slice_end, 0.00001F));
  CC_CHECK(ones_left[448] > target + 0.001F);
  CC_CHECK(nearlyEqual(ones_left[512], target, 0.00001F));
  CC_CHECK(nearlyEqual(ones_left[639], target, 0.00001F));
}

void checkParameterRamp() {
  using camelcrusher_recalled::CrusherParameterRamp;

  CrusherParameterRamp ramp;
  ramp.prepare(44100.0);  // 441 frames
  ramp.snap(0.0F);
  CC_CHECK(nearlyEqual(ramp.advance(64), 0.0F));

  // Each advance returns the value at the end of the span.
  ramp.setTarget(1.0F);
  CC_CHECK(nearlyEqual(ramp.advance(64), 64.0F / 441.0F));
  CC_CHECK(nearlyEqual(ramp.advance(64), 128.0F / 441.0F));

  // The same target again does not restart the ramp.
  ramp.setTarget(1.0F);
  CC_CHECK(nearlyEqual(ramp.advance(64), 192.0F / 441.0F));

  // A new target starts a fresh 10 ms ramp from where the value is now.
  ramp.setTarget(0.0F);
  const auto from = 192.0F / 441.0F;
  CC_CHECK(nearlyEqual(ramp.advance(147), from * (1.0F - 147.0F / 441.0F)));
  CC_CHECK(nearlyEqual(ramp.advance(1000), 0.0F));
  CC_CHECK(nearlyEqual(ramp.advance(64), 0.0F));

  // Without an advance the value stays put.
  ramp.setTarget(0.5F);
  CC_CHECK(nearlyEqual(ramp.value(), 0.0F));

  ramp.prepare(48000.0);  // 480 frames
  ramp.snap(0.0F);
  ramp.setTarget(1.0F);
  CC_CHECK(nearlyEqual(ramp.advance(240), 0.5F));
}

}  // namespace

int main() {
  LegacyChunk synthetic_chunk;
  synthetic_chunk.programs.push_back(makeProgram("Neutral", 0.10F));
  synthetic_chunk.programs.push_back(makeProgram("Driven", 0.20F));

  const auto encoded = encodeLegacyChunk(synthetic_chunk);
  const auto decoded = decodeLegacyChunk(encoded);
  CC_CHECK(decoded.ok());
  CC_CHECK(decoded.chunk.has_value());

  auto explicit_values = decoded.chunk->programs[1].parameter_values;
  explicit_values[0] = 1.0F;   // dist on
  explicit_values[1] = 0.85F;  // dist mech
  explicit_values[2] = 0.75F;  // dist tube
  explicit_values[3] = 1.0F;   // filter on
  explicit_values[4] = 0.15F;  // low cutoff
  explicit_values[5] = 0.60F;  // resonance
  explicit_values[6] = 1.0F;   // compressor on
  explicit_values[7] = 0.70F;  // amount
  explicit_values[8] = 0.40F;  // mode
  explicit_values[9] = 1.0F;   // master on
  explicit_values[10] = 0.65F; // mix
  explicit_values[11] = 0.80F; // volume

  const auto imported = importLegacyState(decoded.chunk.value(), 1, explicit_values);
  ModernPluginState modern_state = modernPluginStateFromLegacyImport(imported);
  const auto controls = modernProcessingControlsFromState(modern_state);

  CC_CHECK(controls.distortion_enabled);
  CC_CHECK(controls.filter_enabled);
  CC_CHECK(controls.compressor_enabled);
  CC_CHECK(controls.master_section_enabled);
  CC_CHECK(!controls.global_bypass);
  CC_CHECK(!controls.compressor_phat_enabled);
  CC_CHECK(controls.distortion_mechanical_amount > 0.0F);
  CC_CHECK(controls.distortion_tube_amount > 0.0F);
  CC_CHECK(controls.filter_cutoff_hz < 1000.0F);
  CC_CHECK(controls.wet_mix > 0.0F && controls.wet_mix < 1.0F);
  CC_CHECK(nearlyEqual(controls.output_gain, std::pow(0.80F, 2.737F), 0.00001F));

  checkCurves();
  checkFilter();
  checkCompressor();
  checkOutputStage();
  checkParameterRamp();

  ModernProcessor processor;
  processor.prepare(ModernProcessSpec{
      .sample_rate = 48000.0,
      .max_block_size = 16,
      .channel_count = 2,
  });

  std::vector<float> left(16, 0.0F);
  std::vector<float> right(16, 0.0F);
  left[0] = 0.8F;
  right[0] = 0.8F;

  processor.processBlock(ModernAudioBlock{
                             .left = left,
                             .right = right,
                         },
                         modern_state);

  CC_CHECK(!nearlyEqual(left[0], 0.8F));
  CC_CHECK(!nearlyEqual(right[0], 0.8F));
  CC_CHECK(nearlyEqual(left[0], right[0], 0.00001F));
  CC_CHECK(peakMagnitude(left) <= 1.0F);
  CC_CHECK(peakMagnitude(right) <= 1.0F);

  processor.reset();
  std::vector<float> linked_left(24, 0.35F);
  std::vector<float> linked_right(24, 0.35F);
  linked_left[0] = 0.95F;

  processor.processBlock(ModernAudioBlock{
                             .left = linked_left,
                             .right = linked_right,
                         },
                         modern_state);

  CC_CHECK(linked_left[0] > linked_right[0]);
  CC_CHECK(linked_right[1] < 0.35F);

  processor.reset();
  ModernPluginState right_only_state = makeDefaultModernPluginState();
  right_only_state.state.master_on = 1.0F;
  right_only_state.state.master_mix = 1.0F;
  right_only_state.state.master_volume = 0.5F;
  right_only_state.state.dist_on = 1.0F;
  right_only_state.state.dist_mech = 0.80F;
  right_only_state.state.dist_tube = 0.60F;
  right_only_state.state.mm_filter_on = 1.0F;
  right_only_state.state.mm_filter_cutoff = 0.35F;
  right_only_state.state.mm_filter_res = 0.40F;
  right_only_state.state.compress_on = 1.0F;
  right_only_state.state.compress_amount = 0.70F;
  right_only_state.state.compress_mode = 0.0F;

  std::vector<float> right_only_left(16, 0.0F);
  std::vector<float> right_only_right(16, 0.0F);
  right_only_right[0] = 0.65F;
  right_only_right[2] = -0.30F;

  processor.processBlock(ModernAudioBlock{
                             .left = right_only_left,
                             .right = right_only_right,
                         },
                         right_only_state);

  CC_CHECK(peakMagnitude(right_only_left) < 0.000001F);
  CC_CHECK(!nearlyEqual(right_only_right[0], 0.0F));
  CC_CHECK(!nearlyEqual(right_only_right[2], 0.0F));

  processor.reset();
  ModernPluginState bypass_state = modern_state;
  bypass_state.state.master_on = 0.0F;
  bypass_state.state.master_mix = 1.0F;
  bypass_state.state.master_volume = 0.5F;

  std::vector<float> bypass_left{0.10F, -0.20F, 0.30F, -0.40F};
  std::vector<float> bypass_right{0.10F, -0.20F, 0.30F, -0.40F};
  const auto dry_reference = bypass_left;

  processor.processBlock(ModernAudioBlock{
                             .left = bypass_left,
                             .right = bypass_right,
                         },
                         bypass_state);

  for (std::size_t index = 0; index < dry_reference.size(); ++index) {
    CC_CHECK(nearlyEqual(bypass_left[index], dry_reference[index], 0.00001F));
    CC_CHECK(nearlyEqual(bypass_right[index], dry_reference[index], 0.00001F));
  }

  processor.reset();
  ModernPluginState smooth_compressor_state = modern_state;
  smooth_compressor_state.state.dist_on = 0.0F;
  smooth_compressor_state.state.mm_filter_on = 0.0F;
  smooth_compressor_state.state.compress_on = 1.0F;
  smooth_compressor_state.state.compress_amount = 0.82F;
  smooth_compressor_state.state.compress_mode = 0.0F;
  smooth_compressor_state.state.master_on = 1.0F;
  smooth_compressor_state.state.master_mix = 1.0F;
  smooth_compressor_state.state.master_volume = 0.72F;

  ModernPluginState phat_compressor_state = smooth_compressor_state;
  phat_compressor_state.state.compress_mode = 1.0F;

  std::vector<float> smooth_left(48, 0.0F);
  std::vector<float> smooth_right(48, 0.0F);
  std::vector<float> phat_left(48, 0.0F);
  std::vector<float> phat_right(48, 0.0F);
  for (std::size_t index = 0; index < smooth_left.size(); ++index) {
    const auto phase = static_cast<float>(index) / static_cast<float>(smooth_left.size());
    const auto sample = std::sin(phase * 6.2831853F) * 0.78F;
    smooth_left[index] = sample;
    smooth_right[index] = sample * 0.92F;
    phat_left[index] = smooth_left[index];
    phat_right[index] = smooth_right[index];
  }

  // The compressor's input gain follows the amount of the previous slice, so
  // let one slice of silence through first.
  const auto warm_up = [&processor](const ModernPluginState& state) {
    std::vector<float> silence_left(64, 0.0F);
    std::vector<float> silence_right(64, 0.0F);
    processor.processBlock(ModernAudioBlock{.left = silence_left, .right = silence_right},
                           state);
  };

  warm_up(smooth_compressor_state);
  processor.processBlock(ModernAudioBlock{
                             .left = smooth_left,
                             .right = smooth_right,
                         },
                         smooth_compressor_state);
  processor.reset();
  warm_up(phat_compressor_state);
  processor.processBlock(ModernAudioBlock{
                             .left = phat_left,
                             .right = phat_right,
                         },
                         phat_compressor_state);

  CC_CHECK(sumAbsoluteDifference(smooth_left, phat_left) > 0.25F);
  CC_CHECK(sumAbsoluteDifference(smooth_right, phat_right) > 0.25F);
  CC_CHECK(peakMagnitude(phat_left) <= 1.0F);
  CC_CHECK(peakMagnitude(phat_right) <= 1.0F);

  // The Amount knob spans 0..0.99, as in the original, so the input gain is
  // 1 / (1 - 0.99 * knob). A level far below the knee shows that gain alone.
  for (const auto phat : {0.0F, 1.0F}) {
    for (const auto knob : {0.0F, 0.5F, 0.91F, 0.99F, 1.0F}) {
      processor.reset();
      ModernPluginState amount_state = smooth_compressor_state;
      amount_state.state.compress_amount = knob;
      amount_state.state.compress_mode = phat;
      amount_state.state.master_volume = 1.0F;
      warm_up(amount_state);

      constexpr float kQuietLevel = 0.0001F;
      std::vector<float> quiet_left(64, kQuietLevel);
      std::vector<float> quiet_right(64, kQuietLevel);
      processor.processBlock(ModernAudioBlock{.left = quiet_left, .right = quiet_right},
                             amount_state);

      const auto expected_gain = 1.0F / (1.0F - 0.99F * knob);
      const auto tolerance = expected_gain * 0.001F;
      CC_CHECK(nearlyEqual(quiet_left.back() / kQuietLevel, expected_gain, tolerance));
      CC_CHECK(nearlyEqual(quiet_right.back() / kQuietLevel, expected_gain, tolerance));
      CC_CHECK(nearlyEqual(modernProcessingControlsFromState(amount_state).compressor_amount,
                           0.99F * knob));
    }
  }

  std::cout << "Modern processor smoke test passed\n";
  return 0;
}
