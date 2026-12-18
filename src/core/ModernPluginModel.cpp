#include "camelcrusher_recalled/ModernPluginModel.h"

#include <algorithm>
#include <array>

namespace camelcrusher_recalled {
namespace {

constexpr std::array<ModernPublicParameterDescriptor, kModernPublicParameterCount>
    kModernPublicParameters{{
        {0, LegacyParameterId::kDistOn, "dist_on", "Dist On",
         LegacyParameterValueKind::kSwitchLike},
        {1, LegacyParameterId::kDistMech, "dist_mech", "Dist Mech",
         LegacyParameterValueKind::kContinuousNormalized},
        {2, LegacyParameterId::kDistTube, "dist_tube", "Dist Tube",
         LegacyParameterValueKind::kContinuousNormalized},
        {3, LegacyParameterId::kMmFilterOn, "filter_on", "Filter On",
         LegacyParameterValueKind::kSwitchLike},
        {4, LegacyParameterId::kMmFilterCutoff, "filter_cutoff",
         "Filter Cutoff", LegacyParameterValueKind::kContinuousNormalized},
        {5, LegacyParameterId::kMmFilterRes, "filter_res", "Filter Res",
         LegacyParameterValueKind::kContinuousNormalized},
        {6, LegacyParameterId::kCompressOn, "compress_on", "Compress On",
         LegacyParameterValueKind::kSwitchLike},
        {7, LegacyParameterId::kCompressAmount, "compress_amount",
         "Compress Amount", LegacyParameterValueKind::kContinuousNormalized},
        {8, LegacyParameterId::kCompressMode, "compress_mode",
         "Compress Mode", LegacyParameterValueKind::kContinuousNormalized},
        {9, LegacyParameterId::kMasterOn, "master_on", "Master On",
         LegacyParameterValueKind::kSwitchLike},
        {10, LegacyParameterId::kMasterMix, "master_mix", "Master Mix",
         LegacyParameterValueKind::kContinuousNormalized},
        {11, LegacyParameterId::kMasterVolume, "master_volume",
         "Master Volume", LegacyParameterValueKind::kContinuousNormalized},
    }};

}  // namespace

std::span<const ModernPublicParameterDescriptor> modernPublicParameterDescriptors() {
  return kModernPublicParameters;
}

std::optional<std::size_t> modernPublicParameterIndex(
    const LegacyParameterId legacy_id) {
  for (const auto& descriptor : kModernPublicParameters) {
    if (descriptor.legacy_id == legacy_id) {
      return descriptor.public_index;
    }
  }

  return std::nullopt;
}

std::optional<LegacyParameterId> modernLegacyParameterIdForPublicIndex(
    const std::size_t public_index) {
  if (public_index >= kModernPublicParameters.size()) {
    return std::nullopt;
  }

  return kModernPublicParameters[public_index].legacy_id;
}

float clampModernNormalizedValue(const float value) {
  return std::clamp(value, 0.0F, 1.0F);
}

ModernPublicParameterArray modernPublicParameterArrayFromState(
    const LegacyState& state) {
  ModernPublicParameterArray public_values{};

  for (const auto& descriptor : kModernPublicParameters) {
    public_values[descriptor.public_index] =
        clampModernNormalizedValue(legacyStateValue(state, descriptor.legacy_id));
  }

  return public_values;
}

void applyModernPublicParameterArray(LegacyState& state,
                                     const std::span<const float> public_values) {
  const auto count = std::min(public_values.size(), kModernPublicParameters.size());
  for (std::size_t index = 0; index < count; ++index) {
    setLegacyStateValue(state, kModernPublicParameters[index].legacy_id,
                        clampModernNormalizedValue(public_values[index]));
  }
}

float modernPublicParameterValue(const LegacyState& state,
                                 const std::size_t public_index) {
  const auto legacy_id = modernLegacyParameterIdForPublicIndex(public_index);
  if (!legacy_id.has_value()) {
    return 0.0F;
  }

  return clampModernNormalizedValue(legacyStateValue(state, legacy_id.value()));
}

void setModernPublicParameterValue(LegacyState& state,
                                   const std::size_t public_index,
                                   const float normalized_value) {
  const auto legacy_id = modernLegacyParameterIdForPublicIndex(public_index);
  if (!legacy_id.has_value()) {
    return;
  }

  setLegacyStateValue(state, legacy_id.value(),
                      clampModernNormalizedValue(normalized_value));
}

ModernPluginState modernPluginStateFromLegacyImport(
    const LegacyImportedState& imported_state) {
  return ModernPluginState{
      .state = imported_state.current_state,
      .legacy_preset_bank = imported_state.preset_bank,
      .selected_legacy_program_index = imported_state.selected_program_index,
      .selected_legacy_program_name = imported_state.selected_program_name,
      .legacy_parameter_mismatches = imported_state.parameter_mismatches,
  };
}

std::vector<ModernParameterEdit> modernRandomizeEdits(
    const std::span<const float> public_values, std::mt19937& rng) {
  constexpr float kMechDeviation = 0.6F;
  constexpr float kTubeDeviation = 1.0F;
  constexpr float kPhatOnProbability = 0.5F;

  std::uniform_real_distribution<float> unit(0.0F, 1.0F);
  const auto clippedNormal = [&rng](const float deviation) {
    std::normal_distribution<float> normal(0.0F, deviation);
    return std::clamp(normal(rng), 0.0F, 1.0F);
  };
  const auto isOn = [public_values](const LegacyParameterId id) {
    const auto index = modernPublicParameterIndex(id);
    return index.has_value() && index.value() < public_values.size() &&
           public_values[index.value()] > 0.5F;
  };

  std::vector<ModernParameterEdit> edits;
  const auto set = [&edits](const LegacyParameterId id, const float value) {
    if (const auto index = modernPublicParameterIndex(id); index.has_value()) {
      edits.push_back({.public_index = index.value(), .normalized_value = value});
    }
  };

  if (isOn(LegacyParameterId::kDistOn)) {
    set(LegacyParameterId::kDistMech, clippedNormal(kMechDeviation));
    set(LegacyParameterId::kDistTube, clippedNormal(kTubeDeviation));
  }
  if (isOn(LegacyParameterId::kMmFilterOn)) {
    set(LegacyParameterId::kMmFilterCutoff, unit(rng));
    set(LegacyParameterId::kMmFilterRes, unit(rng));
  }
  if (isOn(LegacyParameterId::kCompressOn)) {
    set(LegacyParameterId::kCompressAmount, unit(rng));
    set(LegacyParameterId::kCompressMode,
        unit(rng) < kPhatOnProbability ? 1.0F : 0.0F);
  }
  return edits;
}

}  // namespace camelcrusher_recalled
