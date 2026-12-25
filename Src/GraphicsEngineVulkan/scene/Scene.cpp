module;
#include <optional>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <glm/ext/matrix_float4x4.hpp>
#include <vulkan/vulkan.hpp>

#include "spdlog/spdlog.h"

module kataglyphis.vulkan.scene;

import kataglyphis.shared.util.utf8_path;
import kataglyphis.vulkan.gltf_loader;
import kataglyphis.vulkan.model;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.object_description;
import kataglyphis.vulkan.scene_config;

namespace Kataglyphis {


Scene::Scene() = default;

Scene::Scene(GltfLoadOptions in_gltfLoadOptions) : gltfLoadOptions(in_gltfLoadOptions) {}

Scene::Scene(GltfLoadOptions in_gltfLoadOptions, std::string startupModel)
  : gltfLoadOptions(in_gltfLoadOptions), startupModelPath(std::move(startupModel))
{}

void Scene::loadModel(const std::shared_ptr<VulkanDevice> &device, vk::CommandPool commandPool)
{
    std::string const modelFileName = sceneConfig::getModelFile();
    spdlog::info("Loading model: {}", Shared::utf8PathText(modelFileName));
    const std::shared_ptr<UploadQueue> queue = uploadQueue.lock();
    GltfLoader loader(device, commandPool);
    loader.setUploadQueue(queue.get());
    std::shared_ptr<Model> const new_model = loader.loadModel(modelFileName, gltfLoadOptions);

    if (new_model) {
        const std::optional<uint32_t> model_index = add_model(new_model);
        spdlog::info("Model added successfully.");
        if (model_index) {
            glm::mat4 const modelMatrix = sceneConfig::getModelMatrix();
            update_model_matrix(modelMatrix, *model_index);
            loadedModelPath = sceneConfig::startupModelRelativePath();
        }
    } else {
        spdlog::error("Failed to load model: {}", Shared::utf8PathText(modelFileName));
        return;
    }
}

std::optional<uint32_t> Scene::loadAdditionalModel(const std::shared_ptr<VulkanDevice> &device,
  vk::CommandPool commandPool,
  const std::string &modelPath,
  const glm::mat4 &modelMatrix)
{
    // Paths are relative to Resources/, and the app and tests run from different working directories.
    const std::string resolved = sceneConfig::resolveModelPath(modelPath);
    spdlog::info("Loading additional model: {}", Shared::utf8PathText(resolved));
    const std::shared_ptr<UploadQueue> queue = uploadQueue.lock();
    GltfLoader loader(device, commandPool);
    loader.setUploadQueue(queue.get());
    std::shared_ptr<Model> const new_model = loader.loadModel(resolved, gltfLoadOptions);
    if (!new_model) {
        spdlog::error("Failed to load additional model: {}", Shared::utf8PathText(modelPath));
        return std::nullopt;
    }

    const std::optional<uint32_t> model_index = add_model(new_model);
    if (!model_index) { return std::nullopt; }
    update_model_matrix(modelMatrix, *model_index);
    spdlog::info("Additional model added at index {}.", *model_index);
    return model_index;
}

void Scene::beginModelLoadAsync()
{
    // The command line's model, else KATAGLYPHIS_MODEL_OVERRIDE, else the build's default: Rust's startup chain.
    startModelParse(startupModelPath.empty() ? sceneConfig::startupModelRelativePath() : startupModelPath, false);
}

void Scene::beginModelReplaceAsync(std::string modelPath)
{
    // Starting now would join the running parse on this thread, freezing the window for the rest of it.
    if (modelLoadPending && !pendingModelParse.isFinished()) {
        queuedReplacePath = std::move(modelPath);
        return;
    }
    startModelParse(std::move(modelPath), true);
}

void Scene::startModelParse(std::string modelPath, bool replacesScene)
{
    // Kept as given, relative where the library lists it: the editor marks the loaded model by this path.
    pendingModelPath = std::move(modelPath);
    const std::string modelFileName = sceneConfig::resolveModelPath(pendingModelPath);
    spdlog::info("Loading model asynchronously: {}", Shared::utf8PathText(modelFileName));
    pendingModelParse.start(modelFileName, gltfLoadOptions);
    modelLoadPending = true;
    pendingLoadReplacesScene = replacesScene;
}

bool Scene::isModelLoadPending() const { return modelLoadPending; }

std::string_view Scene::pendingModelLoadPath() const
{
    if (!modelLoadPending) { return {}; }
    return queuedReplacePath.has_value() ? std::string_view(*queuedReplacePath) : std::string_view(pendingModelPath);
}

bool Scene::pollModelLoad(const std::shared_ptr<VulkanDevice> &device, vk::CommandPool commandPool)
{
    if (!modelLoadPending || !pendingModelParse.isFinished()) { return false; }
    if (queuedReplacePath.has_value()) {
        spdlog::info("Discarding the parse of {}: {} replaces it.",
          Shared::utf8PathText(pendingModelPath),
          Shared::utf8PathText(*queuedReplacePath));
        std::string next = std::move(*queuedReplacePath);
        queuedReplacePath.reset();
        startModelParse(std::move(next), true);
        return false;
    }

    modelLoadPending = false;
    const bool replaces_scene = std::exchange(pendingLoadReplacesScene, false);

    // Only the GPU upload runs here, on the device thread; the worker already parsed.
    std::shared_ptr<Model> new_model;
    std::string parse_error = pendingModelParse.error();
    std::unique_ptr<GltfLoader> parsed = pendingModelParse.takeResult();
    if (!parsed) {
        spdlog::error("Asynchronous model parse of {} failed; the scene keeps what it holds.",
          Shared::utf8PathText(pendingModelPath));
        loadFailure = ModelLoadFailure{ .modelPath = pendingModelPath,
            .error = parse_error.empty() ? std::string("the parse failed") : std::move(parse_error),
            .replacesScene = replaces_scene };
        return false;
    }
    const std::shared_ptr<UploadQueue> queue = uploadQueue.lock();
    GltfLoader uploader(device, commandPool);
    uploader.setUploadQueue(queue.get());
    uploader.adoptParsed(std::move(*parsed));
    new_model = uploader.uploadParsed();
    if (!new_model) {
        spdlog::error("Uploading the parsed model failed.");
        loadFailure = ModelLoadFailure{
            .modelPath = pendingModelPath, .error = "the upload failed", .replacesScene = replaces_scene
        };
        return false;
    }

    if (replaces_scene) {
        // The frames in flight still read the replaced models' buffers, so they leave the scene, not the device.
        replacedModels.insert(replacedModels.end(), model_list.begin(), model_list.end());
        model_list.clear();
        object_descriptions.clear();
        loadedModelPath.clear();
    }
    const std::optional<uint32_t> model_index = add_model(new_model);
    if (model_index) {
        update_model_matrix(sceneConfig::getModelMatrix(), *model_index);
        loadedModelPath = pendingModelPath;
    }
    spdlog::info("Model added successfully (async).");
    return true;
}

std::optional<uint32_t> Scene::add_model(const std::shared_ptr<Model> &model)
{
    // Loaders return nullptr for malformed assets.
    if (!model) {
        spdlog::error("add_model called with a null model - a load failed upstream; scene unchanged.");
        return std::nullopt;
    }
    model_list.push_back(model);
    // One object description per mesh, flattened across models; objectIndex indexes this list.
    for (uint32_t k = 0; k < model->getMeshCount(); ++k) {
        object_descriptions.push_back(model->getMesh(k)->getObjectDescription());
    }
    return getModelCount() - 1U;
}

ScenePoseChange Scene::pose(const AnimationClock &clock)
{
    ScenePoseChange scene_change;
    std::size_t first_description = 0;
    for (const std::shared_ptr<Model> &model : model_list) {
        const PoseChange change = model->pose(clock);
        scene_change.meshes |= change.meshes;
        scene_change.lights |= change.lights;
        const uint32_t mesh_count = model->getMeshCount();
        for (uint32_t k = change.meshes ? mesh_count - model->getPosedMeshCount() : mesh_count; k < mesh_count; ++k) {
            const uint32_t winding = model->getMesh(k)->getObjectDescription().winding;
            uint32_t &described = object_descriptions[first_description + k].winding;
            scene_change.windings |= std::exchange(described, winding) != winding;
        }
        first_description += mesh_count;
    }
    return scene_change;
}

void Scene::update_model_matrix(glm::mat4 model_matrix, uint32_t model_id)
{
    Model *model = findModel(model_id);
    if (model == nullptr) {
        spdlog::error("Wrong model id value! model_id: {}, model_count: {}", model_id, getModelCount());
        return;
    }

    model->set_model(model_matrix);
}

void Scene::cleanUp()
{
    for (std::shared_ptr<Model> const &model : model_list) { model->cleanUp(); }
    for (std::shared_ptr<Model> const &model : replacedModels) { model->cleanUp(); }
    replacedModels.clear();
}

Scene::~Scene() { cleanUp(); }

}// namespace Kataglyphis
