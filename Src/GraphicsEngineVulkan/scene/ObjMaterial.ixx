module;

#include "shared/scene/ObjMaterial.hpp"

export module kataglyphis.vulkan.obj_material;

export using ::ObjMaterial;
export using ::hasLayers;
export using ::isGlass;
export using ::anyTriangleHasLayers;
export using ::anyTriangleIsGlass;
export using ::UV1_SLOT_BASE_COLOR;
export using ::UV1_SLOT_METALLIC_ROUGHNESS;
export using ::UV1_SLOT_NORMAL;
export using ::UV1_SLOT_EMISSIVE;
export using ::UV1_SLOT_OCCLUSION;
export using ::ALPHA_OPAQUE;
export using ::ALPHA_MASK;
export using ::ALPHA_BLEND;
