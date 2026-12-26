// A plain translation unit: bridge headers stay in .cpp files, and SceneEdits.hpp declares these.
#include "scene/SceneEdits.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <glm/glm.hpp>

#include "oxidant_bridge/edits.h"
#include "oxidant_bridge/gltf.h"
#include "shared/scene/ObjMaterial.hpp"

namespace ox = kataglyphis::oxidant::edits;

struct Kataglyphis::EditableScene::Held
{ rust::Box<ox::EditableScene> scene; };

struct Kataglyphis::SceneEdits::Held
{ rust::Box<ox::SceneEdits> edits; };

namespace Kataglyphis {

namespace {

    glm::vec3 toVec3(const std::array<float, 3> &from) { return { from[0], from[1], from[2] }; }

    glm::vec4 toVec4(const std::array<float, 4> &from) { return { from[0], from[1], from[2], from[3] }; }

    std::vector<EditRow> toRows(const rust::Vec<ox::EditRow> &from)
    {
        std::vector<EditRow> rows;
        rows.reserve(from.size());
        for (const ox::EditRow &row : from) {
            rows.push_back(EditRow{ .label = std::string(row.label),
              .tooltip = std::string(row.tooltip),
              .isColor = row.is_color,
              .value = row.value,
              .min = row.min,
              .max = row.max,
              .decimals = row.decimals,
              .suffix = std::string(row.suffix),
              .enabled = row.enabled });
        }
        return rows;
    }

}// namespace

EditableScene::EditableScene(kataglyphis::oxidant::gltf::GltfModel &parsed)
  : held(std::make_unique<const Held>(Held{ .scene = std::move(parsed.editable) }))
{}

EditableScene::~EditableScene() = default;

int EditableScene::materialOfPart(std::uint32_t part) const { return held->scene->material_of_part(part); }

std::string EditableScene::materialTitle(std::size_t material) const
{ return std::string(held->scene->material_title(material)); }

std::vector<std::string> EditableScene::materialNotes(std::size_t material) const
{
    std::vector<std::string> notes;
    for (const rust::String &note : held->scene->material_notes(material)) { notes.emplace_back(note); }
    return notes;
}

std::size_t EditableScene::lightCount() const { return held->scene->light_count(); }

std::string EditableScene::lightTitle(std::size_t light) const { return std::string(held->scene->light_title(light)); }

std::string EditableScene::lightKind(std::size_t light) const { return std::string(held->scene->light_kind(light)); }

SceneEdits::SceneEdits()
{
    static const std::shared_ptr<const Held> kNone = std::make_shared<const Held>(Held{ ox::new_scene_edits() });
    held = kNone;
}

SceneEdits::SceneEdits(const ox::SceneEdits &bridged)
  : held(std::make_shared<const Held>(Held{ bridged.another_edits() }))
{}

template<typename Change> void SceneEdits::change(Change &&apply)
{
    rust::Box<ox::SceneEdits> next = held->edits->another_edits();
    std::forward<Change>(apply)(*next);
    held = std::make_shared<const Held>(Held{ std::move(next) });
}

bool SceneEdits::operator==(const SceneEdits &other) const
{ return held == other.held || held->edits->same_edits(*other.held->edits); }

std::vector<EditRow> SceneEdits::materialRows(const EditableScene &scene, std::size_t material) const
{ return toRows(held->edits->material_rows(*scene.bridged().scene, material)); }

void SceneEdits::setMaterialRow(const EditableScene &scene,
  std::size_t material,
  std::size_t row,
  const std::array<float, 3> &value)
{
    change([&](ox::SceneEdits &next) { next.set_material_row(*scene.bridged().scene, material, row, value); });
}

bool SceneEdits::isMaterialEdited(std::size_t material) const { return held->edits->is_material_edited(material); }

void SceneEdits::resetMaterial(std::size_t material)
{
    change([&](ox::SceneEdits &next) { next.reset_material(material); });
}

std::vector<EditRow> SceneEdits::lightRows(const EditableScene &scene, std::size_t light) const
{ return toRows(held->edits->light_rows(*scene.bridged().scene, light)); }

void SceneEdits::setLightRow(const EditableScene &scene,
  std::size_t light,
  std::size_t row,
  const std::array<float, 3> &value)
{
    change([&](ox::SceneEdits &next) { next.set_light_row(*scene.bridged().scene, light, row, value); });
}

bool SceneEdits::isLightEdited(std::size_t light) const { return held->edits->is_light_edited(light); }

void SceneEdits::resetLight(std::size_t light)
{
    change([&](ox::SceneEdits &next) { next.reset_light(light); });
}

bool SceneEdits::isLightOn(std::size_t light) const { return held->edits->is_light_on(light); }

void SceneEdits::switchLight(const EditableScene &scene, std::size_t light, bool on)
{
    change([&](ox::SceneEdits &next) { next.switch_light(*scene.bridged().scene, light, on); });
}

bool SceneEdits::isSunOn() const { return held->edits->is_sun_on(); }

void SceneEdits::switchSun(bool on)
{
    change([&](ox::SceneEdits &next) { next.switch_sun(on); });
}

std::vector<std::size_t> SceneEdits::changedMaterials(const SceneEdits &before) const
{
    if (held == before.held) { return {}; }
    const rust::Vec<std::size_t> changed = held->edits->changed_materials(*before.held->edits);
    return { changed.begin(), changed.end() };
}

bool SceneEdits::sameLights(const SceneEdits &before) const
{ return held == before.held || held->edits->same_lights(*before.held->edits); }

void SceneEdits::applyTo(ObjMaterial &drawn, const EditableScene &scene, std::size_t material) const
{
    const ox::MaterialNumbers now = held->edits->material_numbers(*scene.bridged().scene, material);
    if (!now.found) { return; }
    drawn.diffuse = toVec3(now.diffuse);
    drawn.dissolve = now.dissolve;
    drawn.emission = toVec3(now.emission);
    drawn.metallic = now.metallic;
    drawn.roughness = now.roughness;
    drawn.dielectric = toVec4(now.dielectric);
    drawn.lobes = toVec4(now.lobes);
    drawn.sheen = toVec4(now.sheen);
    drawn.glass = toVec4(now.glass);
    drawn.absorption = toVec4(now.absorption);
    drawn.film = toVec4(now.film);
    drawn.alphaCutoff = now.alpha_cutoff;
    drawn.normalScale = now.normal_scale;
    drawn.occlusionStrength = now.occlusion_strength;
}

LightNumbers SceneEdits::lightNumbers(const EditableScene &scene, std::size_t light) const
{
    const ox::LightNumbers now = held->edits->light_numbers(*scene.bridged().scene, light);
    return LightNumbers{ .edited = now.edited,
        .color = toVec3(now.color),
        .intensity = now.intensity,
        .range = now.range,
        .cosInner = now.cos_inner,
        .cosOuter = now.cos_outer };
}

const ox::SceneEdits &SceneEdits::bridged() const { return *held->edits; }

}// namespace Kataglyphis
