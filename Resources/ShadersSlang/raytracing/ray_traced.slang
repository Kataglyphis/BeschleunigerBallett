import scene_types;
import ambient_maps;
import blend_chance;
import camera_ray;
import camera_sky;
import cloud_shadow_map;
import glass_rays;
import hdr_safe;
import layered_brdf;
import noise;
import path_integrator;
import punctual_light;
import punctual_lights;
import ray_cone;
import ray_traversal;
import scene_depth;
import scene_fog;
import sun_disk;
import surface_lighting;
import trace_constants;
import transmission;

// The ray-traced mode's shading, which the ray-tracing pipeline's stages and ray_traced_bvh.slang's compute pass share.

// The share of the sun's disk `origin` sees, as in traced.slang: one ray for a hard sun, else five, more if they split.
float sun_share<R : IShadowRays>(R rays, float tan_radius, uint2 pixel, float3 origin, float3 l)
{
    uint count = sun_ray_count(tan_radius);
    float turn = (float(bayer_rank(pixel)) + 0.5) / 64.0;
    uint traced = 0u;
    uint lit = 0u;
    while (traced < count && !sun_rays_agree(traced, lit))
    {
        float3 direction = tan_radius > 0.0 ? sun_disk_direction(l, tan_radius, sun_ray_point(traced, turn)) : l;
        lit += rays.any_hit(shadow_segment(origin, direction, TRACE_TMAX, MEETS_EVERY_BLEND)) ? 0u : 1u;
        traced++;
    }
    return float(lit) / float(traced);
}

// The light a hit that toward_eye has seen sends towards the eye along `V`, its shadow rays traced by `rays`.
float3 ray_traced_light<R : IShadowRays>(R rays, SceneUBO ubo, TracedSurface s, float3 V, float2 energy, uint2 pixel)
{
    // KHR_materials_unlit: return before any lighting or shadow ray.
    if (s.unlit)
        return s.albedo;

    float3 N = s.normal;
    float3 L = normalize(-ubo.dirLight.direction.xyz);
    float4 reflectance = hit_reflectance(s);
    SurfaceLayers layers = s.layers;

    float3 light = float3(0.0);
    if (layers_face(layers, N, L))
    {
        // The clouds dim the sun at full strength, as the path tracer's sun_transmittance does.
        float3 sun = ubo.dirLight.color.rgb * ubo.dirLight.color.w * scene_cloud_transmittance(ubo, s.position);
        // The disk's middle lights the surface; its points only decide how much of it, if it has any light, is seen.
        if (any(sun > 0.0))
        {
            // Shadow rays leave the triangle's own plane, as the path tracer's do.
            light += sun_share(rays, ubo.sunDisk.x, pixel, ray_start(s, L), L)
              * layered_direct(N, V, L, s.albedo, s.metallic, s.roughness, reflectance, sun, energy, layers);
        }
    }

    // Each punctual light with its own shadow ray, which stops short of the light.
    uint punctualCount = punctual_light_count();
    for (uint i = 0u; i < punctualCount; i++)
    {
        PunctualLight punctual = fetch_punctual_light(i);
        PunctualIncidence incidence = punctual_incidence(punctual, s.position);
        if (incidence.attenuation <= 0.0 || !layers_face(layers, N, incidence.l))
            continue;
        float reach = incidence.distance * TRACE_LIGHT_SPAN;
        if (rays.any_hit(shadow_segment(ray_start(s, incidence.l), incidence.l, reach, MEETS_EVERY_BLEND)))
            continue;
        light += layered_direct(N, V, incidence.l, s.albedo, s.metallic, s.roughness, reflectance,
            punctual.radiance * incidence.attenuation, energy, layers);
    }

    // As the raster passes add it: the sky lights what the sun cannot reach, as far as occlusion and the clouds let it.
    float skyAmbient = ubo.dirLight.direction.w * s.occlusion * scene_cloud_ambient(ubo, s.position, N);
    light += skyAmbient * scene_sky_ambient(ubo, s.position, N, V, s.albedo, s.metallic,
        s.roughness, reflectance, energy, layers, N);

    // Emissive is added after shadowing: emitted light is not shadowed, but the coat lies over it.
    return light + s.emissive * coat_transmission(layers);
}

// The cone of `ray`, the camera's through `at` in a frame of `size` pixels: a pixel, or less where a larger picture comes of it.
RayCone ray_traced_cone(GlobalUBO camera, SceneUBO ubo, CameraRay ray, float2 at, float2 size)
{
    return camera_cone(ray, camera_ray_through_pixel(clip_to_world(camera), at + float2(0.0, 1.0), size), exp2(ubo.screenOcclusion.w));
}

// One stretch of a camera ray: from the eye on, or from the last glass.
struct CameraLeg
{
    float3 origin;
    float from;
    float3 direction;
    float reach;
    RayCone cone;
    // The numbers that turn it in frosted glass.
    float2 turn;
    // Whether the surface's light counts, or only the way on.
    bool wants_light;
};

// What a camera ray met: the surface's light towards the eye, before the fog, and how much it covers of what is behind.
struct RayTracedHit
{
    float3 light;
    float coverage;
    // From the leg's origin.
    float distance;
    bool found;
    // Whether `light` counts: a body's skin seen from inside mirrors the body, not the sky.
    bool lit;
    bool glass;
    bool frosted;
    // Through the glass.
    GlassWay way;
};

// Lights the surface that `leg` met, as far as the leg asks, and finds the way on through it.
RayTracedHit lit_hit<R : IShadowRays>(R rays, SceneUBO ubo, TracedSurface s, CameraLeg leg, float distance, uint2 pixel)
{
    float3 v = -leg.direction;
    float2 energy = toward_eye(s, v);
    RayTracedHit hit = {};
    hit.found = true;
    hit.distance = distance;
    hit.coverage = s.coverage;
    hit.lit = leg.wants_light && s.layers.bend >= 1.0;
    if (hit.lit)
        hit.light = ray_traced_light(rays, ubo, s, v, energy, pixel);
    hit.glass = looks_through(s);
    if (hit.glass)
    {
        hit.frosted = s.layers.through_alpha > 0.0;
        hit.way = behind_glass(s, v, energy, leg.turn);
    }
    return hit;
}

// Who finds and lights the surfaces on a camera ray: the pipeline's closest-hit stage, or the compute pass itself.
interface ICameraRays
{
    // lit_hit's of the closest surface that raster draws there; `found` is false when there is none.
    RayTracedHit closest_lit(CameraLeg leg);
}

// One pixel of the traced picture, its alpha the share that surfaces cover, and its NDC depth for the clouds.
struct RayTracedPixel
{
    float4 color;
    float depth;
};

// The camera, and the sky as drawn_camera_sky takes it, for the rays that end there behind glass.
struct RayTracedView
{
    GlobalUBO camera;
    float sky_mode;
    float skybox_yaw;
    uint2 pixel;
    RayCone cone;
};

// What `ray` sees. The sky pass fills the share its surfaces leave uncovered, behind blended ones too, in the sky's own fog.
RayTracedPixel ray_traced_pixel<R : ICameraRays>(RayTracedView view, SceneUBO ubo, CameraRay ray, R rays)
{
    RayTracedPixel pixel;
    // The far plane's until a surface covers most of the pixel, like a depth buffer that nothing wrote.
    pixel.depth = FAR_DEPTH;
    float3 color = float3(0.0);
    // What is left to the sky pass: nothing once glass turns the way there.
    float open = 1.0;
    float turn = (float(bayer_rank(view.pixel)) + 0.5) / 64.0;
    uint count = 1u;
    // A frosted pane's other rays start at the eye again, so there is one place that traces.
    for (uint i = 0u; i < count; i++)
    {
        CameraLeg leg = { ray.origin, 0.0, ray.direction, ray.length, view.cone, glass_draw(i, turn), i == 0u };
        float3 left = float3(1.0);
        float3 medium = float3(0.0);
        // The air's light before the last glass, which through_fog gives what lies behind it once more.
        float3 air = float3(0.0);
        bool through = false;
        // Front to back through the blended surfaces, as raster lays them over each other back to front.
        for (uint layer = 0u; layer < BLEND_LAYERS; layer++)
        {
            RayTracedHit hit = rays.closest_lit(leg);
            if (!hit.found)
            {
                if (through)
                {
                    float3 sky = drawn_camera_sky(ubo, view.sky_mode, view.skybox_yaw, leg.direction);
                    color += left * max(sky_through_fog(ubo, sky, leg.direction) - air, float3(0.0));
                }
                break;
            }
            left *= body_left(medium, hit.distance - leg.from);
            float covered = hit.glass || layer + 1u == BLEND_LAYERS ? 1.0 : hit.coverage;
            float3 position = leg.origin + leg.direction * hit.distance;
            if (hit.lit)
                color += left * covered * max(through_fog(ubo, hit.light, position) - air, float3(0.0));
            if (!through && i == 0u)
                open *= 1.0 - covered;
            if (i == 0u && !hit.glass && pixel.depth == FAR_DEPTH && covered > 0.5)
            {
                float4 clip = mul(view.camera.projection, mul(view.camera.view, float4(position, 1.0)));
                pixel.depth = clip.z / clip.w;
            }
            if (!hit.glass)
            {
                left *= 1.0 - covered;
                if (covered == 1.0)
                    break;
                leg.from = behind_blend(hit.distance);
                continue;
            }
            if (!through)
            {
                count = hit.frosted ? GLASS_RAYS : 1u;
                left /= float(count);
                through = true;
            }
            // What lies before the first glass is the same for all its rays, so the first one alone counts it.
            leg.wants_light = true;
            air = through_fog(ubo, float3(0.0), position);
            left *= hit.way.left;
            if (hit.way.crossed)
                medium = hit.way.absorption;
            leg.cone = bounced_cone(leg.cone, hit.distance, CLEAR_DENSITY);
            leg.origin = hit.way.origin;
            leg.direction = hit.way.direction;
            leg.from = TRACE_TMIN;
            leg.reach = TRACE_TMAX;
        }
    }
    pixel.color = float4(hdr_safe(color), 1.0 - open);
    return pixel;
}
