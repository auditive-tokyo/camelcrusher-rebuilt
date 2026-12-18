#pragma once

#include "camelcrusher_recalled/LegacyImport.h"

#include <array>
#include <cstddef>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace camelcrusher_recalled {

inline constexpr std::size_t kModernPublicParameterCount = 12;

struct ModernPublicParameterDescriptor {
  std::size_t public_index = 0;
  LegacyParameterId legacy_id = LegacyParameterId::kDistOn;
  std::string_view stable_id;
  std::string_view display_name;
  LegacyParameterValueKind value_kind = LegacyParameterValueKind::kContinuousNormalized;
};

using ModernPublicParameterArray =
    std::array<float, kModernPublicParameterCount>;

struct ModernPluginState {
  LegacyState state;
  LegacyPresetBank legacy_preset_bank;
  std::optional<std::size_t> selected_legacy_program_index;
  std::string selected_legacy_program_name;
  std::vector<LegacyParameterMismatch> legacy_parameter_mismatches;
};

std::span<const ModernPublicParameterDescriptor> modernPublicParameterDescriptors();
std::optional<std::size_t> modernPublicParameterIndex(LegacyParameterId legacy_id);
std::optional<LegacyParameterId> modernLegacyParameterIdForPublicIndex(
    std::size_t public_index);

float clampModernNormalizedValue(float value);
ModernPublicParameterArray modernPublicParameterArrayFromState(
    const LegacyState& state);
void applyModernPublicParameterArray(LegacyState& state,
                                     std::span<const float> public_values);
float modernPublicParameterValue(const LegacyState& state,
                                 std::size_t public_index);
void setModernPublicParameterValue(LegacyState& state,
                                   std::size_t public_index,
                                   float normalized_value);

ModernPluginState modernPluginStateFromLegacyImport(
    const LegacyImportedState& imported_state);

struct ModernParameterEdit {
  std::size_t public_index = 0;
  float normalized_value = 0.0F;
};

// The Random button, as the original does it: only the sections that are on
// get new settings, and no switch, Master On, Mix or Volume changes.
//   Dist on:     Mech, Tube = normal with mean 0 (deviation 0.6 and 1),
//                clipped to 0..1, so each is 0 half the time
//   Filter on:   Cutoff, Res = uniform 0..1
//   Compress on: Amount = uniform 0..1, Phat (Compress Mode) = on half the time
// public_values are the current values, by public index. Returns the edits to
// apply, by public index.
std::vector<ModernParameterEdit> modernRandomizeEdits(
    std::span<const float> public_values, std::mt19937& rng);

}  // namespace camelcrusher_recalled
