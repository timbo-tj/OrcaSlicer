#include <catch2/catch_all.hpp>

#include "libslic3r/Exception.hpp"
#include "libslic3r/Model.hpp"
#include "libslic3r/Print.hpp"
#include "libslic3r/PrintConfig.hpp"
#include "libslic3r/TriangleMesh.hpp"

#include <algorithm>
#include <vector>

using namespace Slic3r;

namespace {

struct ScopedPipelineHook
{
    explicit ScopedPipelineHook(Print::SlicingPipelineHookFn hook) { Print::set_slicing_pipeline_hook_fn(std::move(hook)); }
    ~ScopedPipelineHook() { Print::set_slicing_pipeline_hook_fn(nullptr); }
};

} // namespace

TEST_CASE("An interrupted pass runs every pipeline step again", "[Print][slicing_pipeline]")
{
    using Step = SlicingPipelineStepPlugin;
    // posSlice: Orca has the layers, the plugin has not changed them. posIroning: a plugin may have swapped
    // the outlines for the support step, which would have put them back.
    const Step interrupted = GENERATE(Step::posSlice, Step::posIroning, Step::psSkirtBrim);

    std::vector<Step> steps;
    bool              interrupt = true;
    ScopedPipelineHook hook([&](Print& print, const PrintObject*, Step step) {
        steps.push_back(step);
        if (interrupt && step == interrupted) {
            print.cancel();
            throw CanceledException();
        }
    });

    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    config.set_key_value("slicing_pipeline_plugin", new ConfigOptionStrings({"Any"}));
    Model model;
    model.add_object("cube", "", make_cube(20, 20, 20))->add_instance()->set_offset(Vec3d(100., 100., 0.));

    Print print;
    print.apply(model, config);
    REQUIRE_THROWS_AS(print.process(), CanceledException);

    // The next pass follows a change that by itself would keep the sliced layers.
    interrupt = false;
    steps.clear();
    print.restart();
    config.set_key_value("sparse_infill_density", new ConfigOptionPercent(35));
    print.apply(model, config);
    print.process();

    for (Step step : {Step::posSlice, Step::posIroning, Step::posSupportMaterial, Step::posSimplifyPath, Step::psSkirtBrim})
        CHECK(std::count(steps.begin(), steps.end(), step) == 1);
}
