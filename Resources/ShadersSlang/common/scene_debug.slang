import cascade_visibility;
import cascaded_shadow;
import scene_types;
// Callers compare with its DEBUG_VIEW_* and hand over surface_lighting.slang's SurfacePoint.
__exported import debug_view;

// The debug view the scene UBO asks for, in place of the lit picture.

// DEBUG_VIEW_OFF for the lit picture.
uint scene_debug_view(ConstantBuffer<SceneUBO> ubo)
{
    return uint(ubo.debugView.x);
}

// What the view shows of a surface as the G-buffer hands it over, so both raster paths agree.
float3 scene_debug_color(ConstantBuffer<SceneUBO> ubo, SurfacePoint s)
{
    float viewDepth = dot(s.position - ubo.cam_pos.xyz, normalize(ubo.view_dir.xyz));
    UboCascadeMap map = { ubo };
    int count = clamp(int(ubo.numCascades), 0, CASCADE_COUNT);
    int cascade = find_cascade(map, s.position, viewDepth, ubo.cascadeSplits.xy, count).cascade;
    return debug_view_color(scene_debug_view(ubo), s, viewDepth, ubo.debugView.y, cascade);
}
