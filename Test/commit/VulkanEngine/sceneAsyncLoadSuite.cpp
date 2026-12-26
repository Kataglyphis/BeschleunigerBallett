#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <thread>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "RepoFiles.hpp"
#include "ScopedTempDir.hpp"
#include "scene/TextureFit.hpp"

// After the standard headers: GCC 16.2 imports it as a header unit and then sees their operators twice.
#include <vulkan/vulkan.hpp>

import kataglyphis.vulkan.scene;
import kataglyphis.vulkan.model;

using Kataglyphis::LoadTarget;
using Kataglyphis::Model;
using Kataglyphis::RestoreState;
using Kataglyphis::Scene;
using Kataglyphis::TestSupport::ScopedTempDir;

namespace {

std::shared_ptr<Model> modelFrom(const std::string &path)
{
    auto model = std::make_shared<Model>();
    model->setSourcePath(path);
    return model;
}

// Polled as RendererHost::update polls it, between frames, until the workers are done.
RestoreState preparedRestore(Scene &scene, const LoadTarget &target = {})
{
    RestoreState state = RestoreState::Parsing;
    for (int poll = 0; poll < 2000 && state == RestoreState::Parsing; ++poll) {
        state = scene.prepareRestore(target);
        if (state == RestoreState::Parsing) { std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
    }
    return state;
}

}// namespace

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

// A move to another device: the files are read while the scene still draws, and only then does it let go of them.
TEST(SceneRestore, ASceneLetsGoOfItsDeviceAndStaysPendingUntilItsModelsAreBack)
{
    const std::string cube = Kataglyphis::TestSupport::oxidantGltfFixture("cube_on_plane.gltf");
    Scene scene;
    ASSERT_EQ(preparedRestore(scene), RestoreState::Ready) << "an empty scene has nothing to read";
    ASSERT_TRUE(scene.add_model(modelFrom(cube)).has_value());
    scene.update_model_matrix(glm::translate(glm::mat4(1.0F), glm::vec3(1.0F, 2.0F, 3.0F)), 0);

    ASSERT_EQ(preparedRestore(scene), RestoreState::Ready);
    EXPECT_EQ(scene.getModelCount(), 1U) << "reading the files took the model that still draws";
    EXPECT_FALSE(scene.isModelLoadPending()) << "the editor would show a load nobody asked for";

    scene.releaseDevice();
    EXPECT_EQ(scene.getModelCount(), 0U) << "a model stayed on the device that goes";
    EXPECT_TRUE(scene.isModelLoadPending());
    EXPECT_EQ(scene.pendingModelLoadPath(), cube);
    scene.cancelRestore();
    EXPECT_FALSE(scene.isModelLoadPending());
}

// A device that traces in compute needs more of the file, so what was read for another one does not serve it.
TEST(SceneRestore, ADeviceThatNeedsAnotherParseReadsTheFileAgain)
{
    const ScopedTempDir dir("restore-target");
    ASSERT_FALSE(dir.path().empty());
    const std::filesystem::path copy = dir.path() / "cube.gltf";
    std::error_code error;
    std::filesystem::copy_file(Kataglyphis::TestSupport::oxidantGltfFixture("cube_on_plane.gltf"), copy, error);
    ASSERT_FALSE(error) << error.message();
    Scene scene;
    ASSERT_TRUE(scene.add_model(modelFrom(copy.string())).has_value());
    ASSERT_EQ(preparedRestore(scene), RestoreState::Ready);

    // Gone, so only what was read before can still answer.
    ASSERT_TRUE(std::filesystem::remove(copy, error)) << error.message();
    EXPECT_EQ(preparedRestore(scene), RestoreState::Ready) << "the same device had the file read twice";
    EXPECT_EQ(preparedRestore(scene, LoadTarget{ .traceBvh = true }), RestoreState::Failed)
      << "a parse without the BVH counts for a device that traces it";
}

// The restored scene is a load too: with the switch flipped since the first read, its meshes need their levels.
TEST(SceneRestore, AFlippedLevelsOfDetailSwitchReadsTheFileAgain)
{
    const ScopedTempDir dir("restore-levels");
    ASSERT_FALSE(dir.path().empty());
    const std::filesystem::path copy = dir.path() / "cube.gltf";
    std::error_code error;
    std::filesystem::copy_file(Kataglyphis::TestSupport::oxidantGltfFixture("cube_on_plane.gltf"), copy, error);
    ASSERT_FALSE(error) << error.message();
    Scene scene;
    ASSERT_TRUE(scene.add_model(modelFrom(copy.string())).has_value());
    ASSERT_EQ(preparedRestore(scene), RestoreState::Ready);

    // Gone, so a second read fails.
    ASSERT_TRUE(std::filesystem::remove(copy, error)) << error.message();
    scene.setLevelChains(false);
    EXPECT_EQ(preparedRestore(scene), RestoreState::Ready) << "the switch as it was had the file read twice";
    scene.setLevelChains(true);
    EXPECT_EQ(preparedRestore(scene), RestoreState::Failed) << "a parse without levels counts for one with them";
}

TEST(SceneRestore, AFileThatIsGoneIsNamedWhileTheSceneStillDraws)
{
    const ScopedTempDir dir("restore-fails");
    ASSERT_FALSE(dir.path().empty());
    const std::string gone = (dir.path() / "gone.gltf").string();
    Scene scene;
    ASSERT_TRUE(scene.add_model(modelFrom(gone)).has_value());

    ASSERT_EQ(preparedRestore(scene), RestoreState::Failed);
    EXPECT_EQ(scene.restoreFailure().modelPath, gone);
    EXPECT_FALSE(scene.restoreFailure().error.empty());
    EXPECT_EQ(scene.getModelCount(), 1U);

    // After a lost device nobody could ask first: the scene stays empty and the editor says which file it was.
    scene.releaseDevice();
    for (int poll = 0; poll < 2000 && scene.isModelLoadPending(); ++poll) {
        EXPECT_FALSE(scene.pollRestore({}, {})) << "a parse that failed brought a model back";
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    ASSERT_FALSE(scene.isModelLoadPending());
    const std::optional<Kataglyphis::ModelLoadFailure> failure = scene.takeModelLoadFailure();
    ASSERT_TRUE(failure.has_value());
    EXPECT_EQ(failure->modelPath, gone);
    EXPECT_TRUE(failure->replacesScene);
}
