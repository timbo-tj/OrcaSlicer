#include <catch2/catch_all.hpp>

#include <chrono>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

#include <boost/filesystem.hpp>
#include <nlohmann/json.hpp>

#include "libslic3r/PrintConfig.hpp"
#include "slic3r/plugin/PluginConfig.hpp"
#include "slic3r/plugin/PluginFsUtils.hpp"
#include "slic3r/plugin/PluginManager.hpp"
#include "slic3r/plugin/PluginSettings.hpp"
#include "slic3r/plugin/PythonInterpreter.hpp"
#include "plugin_test_utils.hpp"

using namespace Slic3r;
using json = nlohmann::json;

namespace {

const PluginCapabilityId ID{PluginCapabilityType::SlicingPipeline, "Test Arcs", "test-plugin"};
const std::string        SELECTION = "slicing_pipeline_plugin";
const std::string        OVERRIDES = "print_plugin_config_overrides";

std::string id(const std::string& key) { return "plugin:Test Arcs:" + key; }

json declaration()
{
    return json::parse(R"({
        "page": "Arcs", "switch": "enabled",
        "groups": [
            {"title": "Arcs", "settings": [
                {"key": "enabled", "label": "Use arcs", "type": "bool", "default": true},
                {"key": "mode", "label": "Mode", "type": "select", "options": [["arc", "Arc"], ["wave", "Wave"]], "default": "arc"},
                {"key": "spacing", "label": "Spacing", "type": "float", "unit": "mm", "min": 0.1, "max": 2, "default": 0.4,
                 "level": "advanced", "visible_when": {"mode": ["arc"]}}]},
            {"title": "Cooling", "settings": [
                {"key": "fan", "label": "Fan", "type": "percent", "default": 50},
                {"key": "rings", "label": "Rings", "type": "int", "default": 2},
                {"key": "note", "label": "Note", "type": "string", "default": ""}]}]
    })");
}

DynamicPrintConfig preset(const std::vector<std::string>& selected, const json& config = nullptr)
{
    DynamicPrintConfig result;
    result.set_key_value(SELECTION, new ConfigOptionStrings(selected));
    std::string text;
    if (!config.is_null()) {
        CapabilityConfigDocument overrides;
        overrides.upsert({ID, "1.0", config});
        text = serialize_plugin_overrides(overrides);
    }
    result.set_key_value(OVERRIDES, new ConfigOptionString(text));
    return result;
}

json stored(const DynamicPrintConfig& config)
{
    CapabilityConfigDocument document;
    std::string              error;
    REQUIRE(parse_plugin_overrides(config.opt_string(OVERRIDES), document, error));
    const auto entry = document.find(ID);
    return entry ? entry->config : json();
}

std::vector<std::string> edit(const PluginSettings& settings, DynamicPrintConfig& config, const DynamicPrintConfig& saved,
                              const std::string& key, ConfigOption* value)
{
    PluginSettingsConfig values = settings.resolve(config);
    values.set_key_value(id(key), value);
    return settings.store(config, saved, values, id(key));
}

} // namespace

TEST_CASE("A settings declaration becomes typed options", "[PluginSettings]")
{
    const PluginSettings settings(ID, declaration());
    CHECK(settings.page() == "Arcs");
    CHECK(settings.switch_id() == id("enabled"));
    REQUIRE(settings.groups().size() == 2);
    CHECK(settings.groups()[1].title == "Cooling");

    const ConfigOptionDef* spacing = settings.def().get(id("spacing"));
    REQUIRE(spacing != nullptr);
    CHECK(spacing->type == coFloat);
    CHECK(spacing->sidetext == "mm");
    CHECK(spacing->mode == comAdvanced);
    CHECK(spacing->max == 2.f);
    const ConfigOptionDef* mode = settings.def().get(id("mode"));
    REQUIRE(mode != nullptr);
    CHECK(mode->enum_values == std::vector<std::string>{"arc", "wave"});
    CHECK(mode->enum_labels == std::vector<std::string>{"Arc", "Wave"});
}

TEST_CASE("A malformed settings declaration is refused", "[PluginSettings]")
{
    json bad = declaration();
    SECTION("no page") { bad.erase("page"); }
    SECTION("no groups") { bad["groups"] = json::array(); }
    SECTION("unknown type") { bad["groups"][0]["settings"][0]["type"] = "colour"; }
    SECTION("default of another type") { bad["groups"][1]["settings"][1]["default"] = 2.5; }
    SECTION("default not among the options") { bad["groups"][0]["settings"][1]["default"] = "spiral"; }
    SECTION("key declared twice") { bad["groups"][1]["settings"][0]["key"] = "mode"; }
    SECTION("key with an index mark") { bad["groups"][1]["settings"][0]["key"] = "fan#1"; }
    SECTION("condition on an unknown setting") { bad["groups"][0]["settings"][2]["visible_when"] = {{"nope", {1}}}; }
    SECTION("switch that is not a bool") { bad["switch"] = "mode"; }
    CHECK_THROWS_AS(PluginSettings(ID, bad), std::invalid_argument);
}

TEST_CASE("Plugin settings resolve from the preset, then the defaults", "[PluginSettings]")
{
    const PluginSettings settings(ID, declaration());

    const auto values = settings.resolve(preset({"Test Arcs"}, {{"mode", "wave"}, {"spacing", 1}, {"fan", "broken"}}));
    CHECK(values.opt_bool(id("enabled")));
    CHECK(values.option(id("mode"))->getInt() == 1);
    CHECK(values.opt_float(id("spacing")) == 1.);
    CHECK(values.option(id("fan"))->getFloat() == 50.);
    CHECK(values.opt_int(id("rings")) == 2);

    const PluginSettings::Setting& spacing = settings.groups()[0].settings[2];
    CHECK_FALSE(settings.is_visible(spacing, values));
    CHECK(settings.is_visible(spacing, settings.resolve(preset({"Test Arcs"}))));

    // The switch tells whether the capability runs, not only what its config says.
    CHECK_FALSE(settings.resolve(preset({})).opt_bool(id("enabled")));
    CHECK_FALSE(settings.is_active(preset({})));
    CHECK(settings.is_active(preset({"Test Arcs"})));
    CHECK_FALSE(settings.is_active(preset({"Test Arcs"}, {{"enabled", false}})));
}

TEST_CASE("Storing a plugin setting keeps everything else in the config", "[PluginSettings]")
{
    const PluginSettings     settings(ID, declaration());
    const DynamicPrintConfig saved  = preset({"Test Arcs"}, {{"spacing", 0.4}, {"retries", {"a", "b"}}});
    DynamicPrintConfig       edited = saved;

    CHECK(edit(settings, edited, saved, "spacing", new ConfigOptionFloat(0.6)) == std::vector<std::string>{OVERRIDES});
    CHECK(stored(edited) == json({{"spacing", 0.6}, {"retries", {"a", "b"}}}));
    CHECK(settings.diff(saved, edited) == std::vector<std::string>{id("spacing")});

    // A setting the saved config did not mention, set and set back: nothing is left behind.
    edit(settings, edited, saved, "rings", new ConfigOptionInt(3));
    edit(settings, edited, saved, "rings", new ConfigOptionInt(2));
    edit(settings, edited, saved, "spacing", new ConfigOptionFloat(0.4));
    CHECK(edited.opt_string(OVERRIDES) == saved.opt_string(OVERRIDES));
    CHECK(edited == saved);

    CHECK(edit(settings, edited, saved, "spacing", new ConfigOptionFloat(0.4)).empty());
}

TEST_CASE("The switch selects the capability and keeps its settings when turned off", "[PluginSettings]")
{
    const PluginSettings settings(ID, declaration());

    SECTION("not selected in the saved preset")
    {
        const DynamicPrintConfig saved  = preset({"Other"});
        DynamicPrintConfig       edited = saved;
        CHECK(edit(settings, edited, saved, "enabled", new ConfigOptionBool(true)) == std::vector<std::string>{SELECTION, OVERRIDES});
        CHECK(edited.option<ConfigOptionStrings>(SELECTION)->values == std::vector<std::string>{"Other", "Test Arcs"});
        CHECK(settings.is_active(edited));

        // Settings changed meanwhile survive being switched off, until they are undone too.
        edit(settings, edited, saved, "rings", new ConfigOptionInt(4));
        edit(settings, edited, saved, "enabled", new ConfigOptionBool(false));
        CHECK_FALSE(settings.is_active(edited));
        CHECK(settings.resolve(edited).opt_int(id("rings")) == 4);
        edit(settings, edited, saved, "rings", new ConfigOptionInt(2));
        CHECK(edited == saved);
    }
    SECTION("selected in the saved preset")
    {
        const DynamicPrintConfig saved  = preset({"Test Arcs"}, {{"spacing", 0.7}});
        DynamicPrintConfig       edited = saved;
        CHECK(edit(settings, edited, saved, "enabled", new ConfigOptionBool(false)) == std::vector<std::string>{OVERRIDES});
        CHECK(edited.option<ConfigOptionStrings>(SELECTION)->values == std::vector<std::string>{"Test Arcs"});
        CHECK(stored(edited) == json({{"spacing", 0.7}, {"enabled", false}}));

        edit(settings, edited, saved, "enabled", new ConfigOptionBool(true));
        CHECK(edited == saved);
    }
}

TEST_CASE("A capability's get_settings() is read when its plugin loads", "[PluginSettings][Python]")
{
    ScopedDataDir  python_data_dir{"plugin-python"};
    PluginManager& manager = PluginManager::instance();
    struct Shutdown
    {
        ~Shutdown() { PluginManager::instance().shutdown(); }
    } shutdown;
    if (!manager.initialize())
        SKIP("Bundled Python interpreter unavailable: " + PythonInterpreter::instance().last_error());

    ScopedDataDir data_dir("plugin-settings");
    const auto    dir = boost::filesystem::path(get_orca_plugins_dir()) / "SettingsProbe";
    boost::filesystem::create_directories(dir);
    std::ofstream((dir / "SettingsProbe.py").string(), std::ios::binary) << R"PY(# /// script
# requires-python = ">=3.12"
#
# [tool.orcaslicer.plugin]
# name = "Settings Probe"
# description = "Declares settings"
# author = "OrcaSlicer"
# version = "1.0"
# type = "slicing-pipeline"
# ///
import orca

class Declares(orca.slicing.SlicingPipelineCapabilityBase):
    def get_name(self):
        return "Declares"

    def get_settings(self):
        return {"page": "Probe", "groups": [{"title": "Main", "settings": [
            {"key": "size", "label": "Size", "type": "float", "default": 1.5}]}]}

    def execute(self, ctx):
        return orca.ExecutionResult.success()

class Malformed(Declares):
    def get_name(self):
        return "Malformed"

    def get_settings(self):
        return {"page": "Probe"}

class Silent(orca.slicing.SlicingPipelineCapabilityBase):
    def get_name(self):
        return "Silent"

    def execute(self, ctx):
        return orca.ExecutionResult.success()

@orca.plugin
class SettingsProbePackage(orca.base):
    def register_capabilities(self):
        orca.register_capability(Declares)
        orca.register_capability(Malformed)
        orca.register_capability(Silent)
)PY";

    manager.get_config().load();
    manager.discover_plugins(/*async=*/false, /*clear=*/true);
    std::string error;
    manager.load_plugin("SettingsProbe", /*skip_deps=*/true, {});
    REQUIRE(manager.wait_for_plugin_load("SettingsProbe", std::chrono::seconds(120), error));
    INFO("load error: " << error);
    REQUIRE(manager.is_plugin_loaded("SettingsProbe"));

    // All three load; only the one with a sound declaration gets a page.
    CHECK(manager.get_plugin_capabilities("SettingsProbe").size() == 3);
    const auto loaded = loaded_plugin_settings();
    REQUIRE(loaded.size() == 1);
    CHECK(loaded.front()->capability().name == "Declares");
    CHECK(loaded.front()->page() == "Probe");

    manager.unload_plugin("SettingsProbe");
}
