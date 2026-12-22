#include "PluginSettings.hpp"

#include <algorithm>
#include <stdexcept>
#include <tuple>

#include "libslic3r/Preset.hpp"
#include "slic3r/plugin/PluginConfig.hpp"
#include "slic3r/plugin/PluginManager.hpp"

namespace Slic3r {

namespace {

const std::string& overrides_key()
{
    static const std::string key = Preset::plugin_overrides_key(Preset::TYPE_PRINT);
    return key;
}

[[noreturn]] void malformed(const std::string& what)
{
    throw std::invalid_argument("get_settings(): " + what);
}

std::string text(const nlohmann::json& declaration, const char* key, bool required = false)
{
    const auto it = declaration.find(key);
    if (it == declaration.end()) {
        if (required)
            malformed(std::string("missing \"") + key + "\"");
        return {};
    }
    if (!it->is_string() || (required && it->get_ref<const std::string&>().empty()))
        malformed(std::string("\"") + key + "\" must be " + (required ? "a non-empty string" : "a string"));
    return it->get<std::string>();
}

const nlohmann::json& list(const nlohmann::json& declaration, const char* key)
{
    const auto it = declaration.find(key);
    if (it == declaration.end() || !it->is_array() || it->empty())
        malformed(std::string("\"") + key + "\" must be a non-empty list");
    return *it;
}

ConfigOptionType option_type(const std::string& name)
{
    static const std::map<std::string, ConfigOptionType> types{{"bool", coBool},       {"int", coInt},       {"float", coFloat},
                                                               {"percent", coPercent}, {"string", coString}, {"select", coEnum}};
    const auto it = types.find(name);
    if (it == types.end())
        malformed("unknown type \"" + name + "\"");
    return it->second;
}

ConfigOptionMode option_mode(const std::string& name)
{
    if (name.empty() || name == "simple")
        return comSimple;
    if (name == "advanced")
        return comAdvanced;
    if (name == "expert")
        return comExpert;
    malformed("unknown level \"" + name + "\"");
}

// Null when the value does not fit the option's type.
std::unique_ptr<ConfigOption> to_option(const ConfigOptionDef& def, const nlohmann::json& value)
{
    switch (def.type) {
    case coBool:
        if (value.is_boolean())
            return std::make_unique<ConfigOptionBool>(value.get<bool>());
        break;
    case coInt:
        if (value.is_number_integer())
            return std::make_unique<ConfigOptionInt>(value.get<int>());
        break;
    case coFloat:
        if (value.is_number())
            return std::make_unique<ConfigOptionFloat>(value.get<double>());
        break;
    case coPercent:
        if (value.is_number())
            return std::make_unique<ConfigOptionPercent>(value.get<double>());
        break;
    case coString:
        if (value.is_string())
            return std::make_unique<ConfigOptionString>(value.get<std::string>());
        break;
    case coEnum:
        if (value.is_string())
            if (const auto it = def.enum_keys_map->find(value.get<std::string>()); it != def.enum_keys_map->end())
                return std::make_unique<ConfigOptionEnumGeneric>(def.enum_keys_map, it->second);
        break;
    default: break;
    }
    return nullptr;
}

nlohmann::json to_json(const ConfigOptionDef& def, const ConfigOption& option)
{
    switch (def.type) {
    case coBool: return option.getBool();
    case coInt: return option.getInt();
    case coFloat:
    case coPercent: return option.getFloat();
    case coString: return static_cast<const ConfigOptionString&>(option).value;
    case coEnum: return def.enum_values.at(size_t(option.getInt()));
    default: return nullptr;
    }
}

CapabilityConfigDocument stored_overrides(const DynamicConfig& preset)
{
    CapabilityConfigDocument document;
    std::string              error;
    if (const auto* stored = preset.option<ConfigOptionString>(overrides_key()))
        parse_plugin_overrides(stored->value, document, error);
    return document;
}

// The preset option that selects capabilities of this type; null when the preset has none.
const ConfigOptionStrings* selection(const DynamicConfig& preset, const PluginCapabilityId& capability, std::string& key)
{
    const std::string type = plugin_capability_type_to_string(capability.type);
    for (const auto& [opt_key, def] : print_config_def.options)
        if (def.plugin_type == type)
            if (const auto* option = preset.option<ConfigOptionStrings>(opt_key)) {
                key = opt_key;
                return option;
            }
    return nullptr;
}

bool is_selected(const DynamicConfig& preset, const PluginCapabilityId& capability)
{
    std::string key;
    const auto* selected = selection(preset, capability, key);
    return selected != nullptr && std::find(selected->values.begin(), selected->values.end(), capability.name) != selected->values.end();
}

} // namespace

PluginSettings::PluginSettings(PluginCapabilityId capability, const nlohmann::json& declaration) : m_capability(std::move(capability))
{
    if (!declaration.is_object())
        malformed("expected a dict");
    // '#' separates an option key from its vector index throughout the settings pages.
    if (m_capability.name.find('#') != std::string::npos)
        malformed("a capability with settings cannot have '#' in its name");

    m_page = text(declaration, "page", true);
    for (const nlohmann::json& group : list(declaration, "groups")) {
        if (!group.is_object())
            malformed("a group must be a dict");
        m_groups.push_back({text(group, "title", true), {}});
        for (const nlohmann::json& setting : list(group, "settings"))
            m_groups.back().settings.push_back(parse_setting(setting));
    }
    parse_conditions();

    if (const std::string key = text(declaration, "switch"); !key.empty()) {
        m_switch_id                = option_id(key);
        const ConfigOptionDef* def = m_def.get(m_switch_id);
        if (def == nullptr || def->type != coBool)
            malformed("\"switch\" must name a bool setting");
    }
}

std::string PluginSettings::option_id(const std::string& key) const { return "plugin:" + m_capability.name + ":" + key; }

PluginSettings::Setting PluginSettings::parse_setting(const nlohmann::json& declaration)
{
    if (!declaration.is_object())
        malformed("a setting must be a dict");

    Setting setting;
    setting.key       = text(declaration, "key", true);
    setting.option_id = option_id(setting.key);
    if (setting.key.find('#') != std::string::npos)
        malformed("\"key\" cannot contain '#'");
    if (m_def.has(setting.option_id))
        malformed("\"" + setting.key + "\" is declared twice");

    ConfigOptionDef* def = m_def.add(setting.option_id, option_type(text(declaration, "type", true)));
    def->label           = text(declaration, "label", true);
    def->tooltip         = text(declaration, "tooltip");
    def->sidetext        = text(declaration, "unit");
    def->mode            = option_mode(text(declaration, "level"));
    for (const auto& [key, limit] : {std::pair<const char*, float*>{"min", &def->min}, std::pair<const char*, float*>{"max", &def->max}})
        if (const auto it = declaration.find(key); it != declaration.end()) {
            if (!it->is_number())
                malformed("\"" + setting.key + "\": \"" + key + "\" must be a number");
            *limit = it->get<float>();
        }

    if (def->type == coEnum) {
        t_config_enum_values& values = m_enum_values[setting.option_id];
        for (const nlohmann::json& choice : list(declaration, "options")) {
            if (!choice.is_array() || choice.size() != 2 || !choice[0].is_string() || !choice[1].is_string())
                malformed("\"" + setting.key + "\": each option must be a [value, label] pair");
            if (!values.emplace(choice[0].get<std::string>(), int(def->enum_values.size())).second)
                malformed("\"" + setting.key + "\": an option is listed twice");
            def->enum_values.push_back(choice[0].get<std::string>());
            def->enum_labels.push_back(choice[1].get<std::string>());
        }
        def->enum_keys_map = &values;
    }

    const auto                    value         = declaration.find("default");
    std::unique_ptr<ConfigOption> default_value = value == declaration.end() ? nullptr : to_option(*def, *value);
    if (default_value == nullptr)
        malformed("\"" + setting.key + "\" needs a \"default\" of its own type");
    def->set_default_value(default_value.release());

    if (const auto it = declaration.find("visible_when"); it != declaration.end()) {
        if (!it->is_object())
            malformed("\"" + setting.key + "\": \"visible_when\" must be a dict");
        for (const auto& [key, values] : it->items()) {
            if (!values.is_array())
                malformed("\"" + setting.key + "\": \"visible_when\" must map each setting to a list of values");
            setting.visible_when[option_id(key)] = values.get<std::vector<nlohmann::json>>();
        }
    }
    return setting;
}

// A condition may name a setting declared after its own, so this runs once all are known.
void PluginSettings::parse_conditions()
{
    for (const Group& group : m_groups)
        for (const Setting& setting : group.settings)
            for (const auto& [id, values] : setting.visible_when) {
                const ConfigOptionDef* def = m_def.get(id);
                if (def == nullptr)
                    malformed("\"" + setting.key + "\": \"visible_when\" names an unknown setting");
                for (const nlohmann::json& value : values)
                    if (to_option(*def, value) == nullptr)
                        malformed("\"" + setting.key + "\": \"visible_when\" lists a value of the wrong type");
            }
}

const PluginSettings::Setting& PluginSettings::setting(const std::string& option_id) const
{
    for (const Group& group : m_groups)
        for (const Setting& setting : group.settings)
            if (setting.option_id == option_id)
                return setting;
    throw std::out_of_range("Unknown plugin setting " + option_id);
}

nlohmann::json PluginSettings::stored_config(const DynamicConfig& preset) const
{
    nlohmann::json config = PresetPluginConfigService().get_effective_config(stored_overrides(preset), m_capability).config;
    return config.is_object() ? config : nlohmann::json::object();
}

nlohmann::json PluginSettings::complete_config(const DynamicConfig& preset) const
{
    nlohmann::json             config = stored_config(preset);
    const PluginSettingsConfig values = resolve(preset);
    for (const Group& group : m_groups)
        for (const Setting& setting : group.settings)
            config[setting.key] = to_json(*m_def.get(setting.option_id), *values.option(setting.option_id));
    return config;
}

bool PluginSettings::is_active(const DynamicConfig& preset) const
{
    return is_selected(preset, m_capability) && (m_switch_id.empty() || resolve(preset).opt_bool(m_switch_id));
}

PluginSettingsConfig PluginSettings::resolve(const DynamicConfig& preset) const
{
    const nlohmann::json config = stored_config(preset);
    PluginSettingsConfig values(m_def);
    for (const Group& group : m_groups)
        for (const Setting& setting : group.settings) {
            const ConfigOptionDef&        def    = *m_def.get(setting.option_id);
            const auto                    stored = config.find(setting.key);
            std::unique_ptr<ConfigOption> value  = stored == config.end() ? nullptr : to_option(def, *stored);
            values.set_key_value(setting.option_id, value ? value.release() : def.default_value->clone());
        }
    if (!m_switch_id.empty() && !is_selected(preset, m_capability))
        values.set_key_value(m_switch_id, new ConfigOptionBool(false));
    return values;
}

std::vector<std::string> PluginSettings::diff(const DynamicConfig& lhs, const DynamicConfig& rhs) const
{
    const PluginSettingsConfig lhs_values = resolve(lhs);
    const PluginSettingsConfig rhs_values = resolve(rhs);
    std::vector<std::string>   ids;
    for (const Group& group : m_groups)
        for (const Setting& setting : group.settings)
            if (*lhs_values.option(setting.option_id) != *rhs_values.option(setting.option_id))
                ids.push_back(setting.option_id);
    return ids;
}

bool PluginSettings::is_visible(const Setting& setting, const PluginSettingsConfig& values) const
{
    return std::all_of(setting.visible_when.begin(), setting.visible_when.end(), [&](const auto& condition) {
        const nlohmann::json value = to_json(*m_def.get(condition.first), *values.option(condition.first));
        return std::find(condition.second.begin(), condition.second.end(), value) != condition.second.end();
    });
}

std::vector<std::string> PluginSettings::store(DynamicConfig& preset, const DynamicConfig& saved,
                                               const PluginSettingsConfig& values, const std::string& option_id) const
{
    std::string selection_key;
    const auto* selected = selection(preset, m_capability, selection_key);
    if (selected == nullptr)
        return {};
    const std::vector<std::string> old_names = selected->values;
    const auto*                    old_text  = preset.option<ConfigOptionString>(overrides_key());
    const std::string              old_overrides = old_text != nullptr ? old_text->value : std::string();
    const auto write_overrides = [&preset](const std::string& text) { preset.set_key_value(overrides_key(), new ConfigOptionString(text)); };

    std::vector<std::string> names = old_names;
    if (option_id == m_switch_id && values.opt_bool(option_id) && !is_selected(preset, m_capability)) {
        names.push_back(m_capability.name);
        preset.set_key_value(selection_key, new ConfigOptionStrings(names));
    }

    CapabilityConfigDocument overrides = stored_overrides(preset);
    if (is_selected(preset, m_capability)) {
        nlohmann::json config          = stored_config(preset);
        config[setting(option_id).key] = to_json(*m_def.get(option_id), *values.option(option_id));
        PresetPluginConfigService().set_preset_override(overrides, m_capability, config);
    } else {
        overrides.erase(m_capability);
    }
    write_overrides(serialize_plugin_overrides(overrides));

    // A capability that is switched off stays selected, because deselecting it discards its settings.
    // Only when they are as saved, in a preset saved without the capability, is there nothing to keep.
    const bool saved_selected = is_selected(saved, m_capability);
    const bool same_selection = is_selected(preset, m_capability) == saved_selected;
    if ((same_selection || (!saved_selected && !m_switch_id.empty())) && complete_config(preset) == complete_config(saved)) {
        if (!same_selection) {
            names.erase(std::find(names.begin(), names.end(), m_capability.name));
            preset.set_key_value(selection_key, new ConfigOptionStrings(names));
        }
        const CapabilityConfigDocument saved_overrides = stored_overrides(saved);
        if (const auto entry = saved_overrides.find(m_capability))
            overrides.upsert(*entry);
        else
            overrides.erase(m_capability);
        const auto* saved_text = saved.option<ConfigOptionString>(overrides_key());
        const bool  same       = overrides.serialize_entries() == saved_overrides.serialize_entries();
        write_overrides(same && saved_text != nullptr ? saved_text->value : serialize_plugin_overrides(overrides));
    }

    // The selection goes first: Orca drops the overrides of capabilities that are not selected.
    std::vector<std::string> changed;
    if (names != old_names)
        changed.push_back(selection_key);
    if (preset.option<ConfigOptionString>(overrides_key())->value != old_overrides)
        changed.push_back(overrides_key());
    return changed;
}

std::vector<PluginSettingsPtr> loaded_plugin_settings()
{
    std::vector<PluginSettingsPtr> result;
    for (const auto& capability : PluginManager::instance().get_plugin_capabilities("", PluginCapabilityType::SlicingPipeline))
        if (PluginSettingsPtr settings = capability->settings())
            result.push_back(std::move(settings));
    std::sort(result.begin(), result.end(), [](const auto& lhs, const auto& rhs) {
        return std::tie(lhs->capability().name, lhs->capability().plugin_key) < std::tie(rhs->capability().name, rhs->capability().plugin_key);
    });
    // Presets refer to a capability by its name alone, so two plugins offering the same one share its settings.
    result.erase(std::unique(result.begin(), result.end(),
                             [](const auto& lhs, const auto& rhs) { return lhs->capability().name == rhs->capability().name; }),
                 result.end());
    return result;
}

} // namespace Slic3r
