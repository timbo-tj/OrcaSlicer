#pragma once

#include <map>
#include <memory>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "libslic3r/PrintConfig.hpp"
#include "slic3r/plugin/PythonPluginInterface.hpp"

namespace Slic3r {

// Typed values of one capability's settings, keyed by option id. It is a DynamicPrintConfig with its
// own definition, so the settings pages show and edit plugin settings with the fields they use for
// Orca's own. The definition belongs to the PluginSettings that created it, which has to outlive it.
class PluginSettingsConfig : public DynamicPrintConfig
{
public:
    explicit PluginSettingsConfig(const ConfigDef& def) : m_def(&def) {}
    const ConfigDef* def() const override { return m_def; }

private:
    const ConfigDef* m_def;
};

// The settings a slicing-pipeline capability declares through get_settings(), for a page of its own
// among the process settings.
//
// The values live where the capability's config already does: in its entry of the process preset's
// print_plugin_config_overrides, over the global capability config. This class translates between
// that JSON and typed options; it holds no values itself. Immutable after construction.
class PluginSettings
{
public:
    struct Setting
    {
        std::string key;       // key in the capability's config
        std::string option_id; // key in the PluginSettingsConfig, unique among all settings
        // Shown only while each of these settings (by option id) has one of the listed values.
        std::map<std::string, std::vector<nlohmann::json>> visible_when;
    };
    struct Group
    {
        std::string          title;
        std::vector<Setting> settings;
    };

    // Throws std::invalid_argument when the declaration is malformed.
    PluginSettings(PluginCapabilityId capability, const nlohmann::json& declaration);
    PluginSettings(const PluginSettings&)            = delete;
    PluginSettings& operator=(const PluginSettings&) = delete;

    const PluginCapabilityId& capability() const { return m_capability; }
    const std::string&        page() const { return m_page; }
    const std::vector<Group>& groups() const { return m_groups; }
    const ConfigDef&          def() const { return m_def; }
    // The setting that turns the capability on; empty when the declaration names none. It reads as off
    // while the preset does not select the capability, and turning it on selects the capability.
    const std::string& switch_id() const { return m_switch_id; }

    // Whether a process preset selects the capability and has it switched on.
    bool is_active(const DynamicConfig& preset) const;
    // The values in effect in a process preset. A missing or mistyped value reads as its default.
    PluginSettingsConfig resolve(const DynamicConfig& preset) const;
    // Option ids whose values differ between two process presets.
    std::vector<std::string> diff(const DynamicConfig& lhs, const DynamicConfig& rhs) const;
    bool is_visible(const Setting& setting, const PluginSettingsConfig& values) const;

    // Writes one setting's value into a process preset and returns the preset options this changed.
    // Going back to the values of `saved`, the preset as last saved, also restores its stored text, so
    // undoing an edit by hand leaves the preset unmodified.
    std::vector<std::string> store(DynamicConfig& preset, const DynamicConfig& saved,
                                   const PluginSettingsConfig& values, const std::string& option_id) const;

private:
    class Def : public ConfigDef
    {
    public:
        using ConfigDef::add;
    };

    Setting        parse_setting(const nlohmann::json& declaration);
    void           parse_conditions();
    const Setting& setting(const std::string& option_id) const;
    std::string    option_id(const std::string& key) const;
    nlohmann::json stored_config(const DynamicConfig& preset) const;
    // The stored config with every declared setting filled in, for comparing two presets.
    nlohmann::json complete_config(const DynamicConfig& preset) const;

    PluginCapabilityId m_capability;
    std::string        m_page;
    std::string        m_switch_id;
    std::vector<Group> m_groups;
    Def                m_def;
    // Referenced by the enum options, so the addresses must not change: std::map keeps them.
    std::map<std::string, t_config_enum_values> m_enum_values;
};

using PluginSettingsPtr = std::shared_ptr<const PluginSettings>;

// Settings of every loaded and enabled capability that declares some, in a stable order.
std::vector<PluginSettingsPtr> loaded_plugin_settings();

} // namespace Slic3r
