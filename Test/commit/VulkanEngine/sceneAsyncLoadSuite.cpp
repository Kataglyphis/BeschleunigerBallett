#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <memory>
#include <thread>

#include <vulkan/vulkan.hpp>

#include "ScopedTempDir.hpp"

import kataglyphis.vulkan.scene;
import kataglyphis.vulkan.model;

using Kataglyphis::Model;
using Kataglyphis::Scene;
using Kataglyphis::TestSupport::ScopedTempDir;

// A pick and a drop replace through here; the pick's old synchronous reload emptied the scene a failed load left.
TEST(SceneAsyncLoad, AFailedReplaceKeepsTheSceneItWouldReplace)
{
    const ScopedTempDir dir("replace-fails");
    ASSERT_FALSE(dir.path().empty());

    Scene scene;
    const auto shown = std::make_shared<Model>();
    ASSERT_TRUE(scene.add_model(shown).has_value());

    scene.beginModelReplaceAsync((dir.path() / "gone.gltf").string());
    ASSERT_TRUE(scene.isModelLoadPending());
    // A failed parse returns before the upload, so no device is needed to see it through.
    for (int poll = 0; poll < 2000 && scene.isModelLoadPending(); ++poll) {
        EXPECT_FALSE(scene.pollModelLoad({}, {})) << "a parse that failed installed a model";
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }

    ASSERT_FALSE(scene.isModelLoadPending()) << "the parse of a missing file never ended";
    ASSERT_EQ(scene.getModelCount(), 1U) << "a replace that did not load emptied the scene";
    EXPECT_EQ(scene.get_model_list().front(), shown) << "a replace that did not load swapped the model";
}
