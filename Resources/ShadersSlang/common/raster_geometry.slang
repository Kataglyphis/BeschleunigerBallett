import scene_types;
import push_constants;
import culled_draw;
import gltf_material;
import base_color;
import mesh_instances;

// One vertex stage for forward and deferred: their parity golden compares the outputs pixel for pixel.

struct RasterVsOut
{
    [vk::invariant] float4 svPosition : SV_Position;
    // xy = TEXCOORD_0, zw = TEXCOORD_1 (base_color.slang's uv_sets).
    float4 texCoords : TEXCOORD0;
    float3 shadingNormal : TEXCOORD1;
    float4 fragmentColor : TEXCOORD2;
    float3 worldPosition : TEXCOORD3;
    float4 worldTangent : TEXCOORD4;
    // What the place makes of a length, for the thickness of a glass body.
    float worldScale : TEXCOORD5;
};

RasterVsOut raster_geometry_vs(
    ConstantBuffer<GlobalUBO> globalUBO,
    PushConstantRasterizer pc,
    uint instance,
    float3 position,
    float3 normal,
    float4 color,
    float2 texCoords,
    float4 tangent,
    float2 texCoords1)
{
    float4x4 model = placed_model(pc.model, pc.instanced, pc.instances, instance);
    RasterVsOut o;
    o.svPosition = mul(mul(mul(globalUBO.projection, globalUBO.view), model), float4(position, 1.0));
    o.worldPosition = mul(model, float4(position, 1.0)).xyz;
    // Unit length at each vertex, as a stored copy's is: a scale that differs by axis would weight one over another.
    o.shadingNormal = normalize_or(mul(normal_transform((float3x3)model), normal), float3(0.0));
    // A tangent is a surface direction, so it takes the model matrix, not the inverse-transpose.
    float handedness = tangent.w * mirror_sign((float3x3)model);
    o.worldTangent = float4(normalize(mul(model, float4(tangent.xyz, 0.0)).xyz), handedness);
    o.texCoords = uv_sets(texCoords, texCoords1);
    o.fragmentColor = color;
    o.worldScale = pow(abs(determinant((float3x3)model)), 1.0 / 3.0);
    return o;
}

// An indirect call's draws share their push constants, so each hands its fragments what they read of them.
struct IndirectVsOut
{
    RasterVsOut surface;
    nointerpolation uint objectIndex : OBJECTINDEX;
    nointerpolation uint firstTriangle : FIRSTTRIANGLE;
};

// What the draw's own push constants would have been.
PushConstantRasterizer culled_draw_constants(PushConstantRasterizer pc, uint index)
{
    CulledDraw draw = pc.draws[index];
    PushConstantRasterizer own;
    own.model = transpose(float4x4(draw.model[0], draw.model[1], draw.model[2], draw.model[3]));
    own.objectIndex = draw.object_index;
    own.instanced = draw.placed;
    own.instances = draw.place;
    own.draws = pc.draws;
    own.firstTriangle = draw.first_triangle;
    return own;
}
