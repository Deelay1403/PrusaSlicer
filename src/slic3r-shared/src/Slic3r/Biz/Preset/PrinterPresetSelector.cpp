#include "Slic3r/Biz/Preset/PrinterPresetSelector.hpp"

#include "Slic3r/Biz/Preset/PresetInteractor.hpp"
#include "Slic3r/Biz/I18N/I18N.hpp"
#include "Slic3r/Domain/Preset/HwConfig.hpp"

#include "Slic3r/Log.hpp"
#include "nlohmann/json.hpp"
#include "fmt/format.h"

#include <algorithm>
#include <cctype>

namespace Slic3r::Biz::Preset {

PrinterPresetSelector::PrinterPresetSelector(PresetInteractor& preset_interactor) :
    m_preset_interactor(preset_interactor)
{}

void PrinterPresetSelector::warn(const std::string& msg)
{
    this->invoke_listeners<IPrinterPresetSelectorListener>([&msg](auto* listener) {
        listener->on_printer_preset_selection_warning(msg);
    });
}

namespace {

/// The string at @p pointer in the material Connect reports in each material slot of
/// @p hw_config, empty where the slot reports none.
std::vector<std::string> connect_material_values(
    const nlohmann::json& printer_json,
    const Domain::Preset::HwPrinterConfig& hw_config,
    const nlohmann::json::json_pointer& pointer
)
{
    std::vector<std::string> values(hw_config.material_slot_count());
    if (!printer_json.contains("tools") || !printer_json["tools"].is_object()) {
        return values;
    }

    for (const auto& [tool_key, tool_json] : printer_json["tools"].items()) {
        // The material slot at the key's address: a tool ("1"), or a slot of a tool's feeder
        // ("0.2" on an MMU, whose tool "0" has no material of its own)
        const tl::expected<Domain::Preset::Address, std::string> address =
            Domain::Preset::to_address(tool_key);
        if (!address.has_value() || !tool_json.is_object()) {
            continue;
        }
        size_t slot_idx = 0;
        auto it         = Domain::Preset::MaterialIterator(hw_config);
        while (it.is_valid() && it.address() != *address) {
            ++it;
            ++slot_idx;
        }
        if (!it.is_valid()) {
            continue;
        }

        if (tool_json.contains("material_package_instance") && tool_json["material_package_instance"].is_object()) {
            const auto& mpi = tool_json["material_package_instance"];
            if (mpi.contains("package") && mpi["package"].is_object()) {
                const auto& pkg = mpi["package"];
                if (pkg.contains("material") && pkg["material"].is_object()) {
                    const auto& mat = pkg["material"];
                    if (mat.contains(pointer) && mat.at(pointer).is_string()) {
                        values[slot_idx] = mat.at(pointer).get<std::string>();
                    }
                }
            }
        }
    }
    return values;
}

} // namespace

PreferredMaterialTypes PrinterPresetSelector::connect_material_types(
    const nlohmann::json& printer_json,
    const Domain::Preset::HwPrinterConfig& hw_config
)
{
    return connect_material_values(printer_json, hw_config, nlohmann::json::json_pointer{"/type"});
}

std::vector<std::string> PrinterPresetSelector::connect_material_uuids(
    const nlohmann::json& printer_json,
    const Domain::Preset::HwPrinterConfig& hw_config
)
{
    return connect_material_values(printer_json, hw_config, nlohmann::json::json_pointer{"/uuid"});
}

std::vector<std::string> PrinterPresetSelector::connect_material_colors(
    const nlohmann::json& printer_json,
    const Domain::Preset::HwPrinterConfig& hw_config
)
{
    std::vector<std::string> colors = connect_material_values(
        printer_json,
        hw_config,
        nlohmann::json::json_pointer{"/primary_color/color_rgba"}
    );
    for (std::string& color : colors) {
        // "#RRGGBBAA" or "#RRGGBB", the slot color has no alpha
        const bool valid =
            (color.size() == 7 || color.size() == 9)
            && color.front() == '#'
            && std::all_of(
                color.begin() + 1,
                color.end(),
                [](unsigned char c) { return std::isxdigit(c) != 0; }
            );
        color = valid ? color.substr(0, 7) : std::string{};
    }
    return colors;
}

void PrinterPresetSelector::warn_material_mismatches(const PreferredMaterialTypes& material_types)
{
    const auto& materials = m_preset_interactor.selected_printer_preset().materials;

    std::vector<std::string> mismatches;
    for (size_t slot_idx = 0, n = std::min(material_types.size(), materials.size());
         slot_idx < n;
         ++slot_idx)
    {
        const std::string& target_type = material_types[slot_idx];
        if (target_type.empty()) {
            continue;
        }
        const auto it = materials[slot_idx].config_box().find("filament_type");
        if (it.item && it.item->template get<std::string>() == target_type) {
            continue;
        }
        SPDLOG_WARN("Connect material sync: No matching material preset found for slot {} (Target type: {})", slot_idx, target_type);
        // TRN Warning line, first {} is the material type, second {} the slot number.
        mismatches.push_back(fmt::format(fmt::runtime(_u8L("No material profile matches {} in slot {}.")), target_type, slot_idx + 1));
    }
    warn_mismatches(mismatches);
}

void PrinterPresetSelector::warn_mismatches(const std::vector<std::string>& mismatches)
{
    if (mismatches.empty()) {
        return;
    }
    std::string msg;
    for (const std::string& mismatch : mismatches) {
        if (!msg.empty()) {
            msg += '\n';
        }
        msg += mismatch;
    }
    warn(msg);
}

} // namespace Slic3r::Biz::Preset
