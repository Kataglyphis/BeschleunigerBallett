import scene_types;
import alpha_test;
import bvh_walk;
import material_fetch;
import path_integrator;
import ray_traversal;

// The rays of a device without ray tracing: OxidANT's bvh_walk over the hierarchies ComputeBvh.cpp keeps on the device.

// kataglyphis_assets::trace_bvh's records; buildIntegrityStructLayoutSuite.cpp holds the compiled offsets to theirs.
static const uint TRIANGLE_MASKED = 0x80000000u;

struct TraceTriangle
{
    float3 p0;
    uint primitive;
    float3 p1;
    // The mesh among its instance's, with TRIANGLE_MASKED.
    uint range;
    float3 p2;
    uint unused;
};

struct TraceInstance
{
    float4 world_to_object[3];
    float4 object_to_world[3];
    BvhNode* nodes;
    TraceTriangle* triangles;
    uint first_object;
    uint unused[3];
};

[vk::binding(TRACE_NODES_BINDING, 1)] StructuredBuffer<BvhNode> traceNodes;
[vk::binding(TRACE_INSTANCES_BINDING, 1)] StructuredBuffer<TraceInstance> traceInstances;

struct SceneBvh : IBvhScene
{
    // Of the instance entered last.
    BvhNode* nodes;
    TraceTriangle* triangles;
    uint first_object;

    // Never empty: the renderer draws a scene without triangles in raster.
    uint top_root()
    {
        return 0u;
    }
    BvhNode node(uint index, bool in_mesh)
    {
        if (in_mesh)
            return nodes[index];
        return traceNodes[index];
    }
    [mutating] void turn_to(TraceInstance inst)
    {
        nodes = inst.nodes;
        triangles = inst.triangles;
        first_object = inst.first_object;
    }
    [mutating] BvhEntry enter(uint instance, TraceRay ray)
    {
        TraceInstance inst = traceInstances[instance];
        turn_to(inst);
        float3x4 into = float3x4(inst.world_to_object[0], inst.world_to_object[1], inst.world_to_object[2]);
        BvhEntry entry;
        entry.origin = mul(into, float4(ray.origin, 1.0));
        entry.direction = mul((float3x3)into, ray.direction);
        entry.root = 0u;
        return entry;
    }
    BvhCorners corners(uint triangle)
    {
        TraceTriangle found = triangles[triangle];
        BvhCorners c = { found.p0, found.p1, found.p2, (found.range & TRIANGLE_MASKED) != 0u };
        return c;
    }
    bool lets_through(BvhCandidate candidate, TraceRay ray)
    {
        TraceTriangle found = triangles[candidate.triangle];
        AlphaCandidate at;
        at.object = first_object + (found.range & ~TRIANGLE_MASKED);
        at.primitive = found.primitive;
        at.barycentrics = candidate.barycentrics;
        at.front_face = candidate.front;
        // The parse for these hierarchies bakes every copy of a mesh, so each is an object of its own.
        at.place = 0u;
        return alpha_lets_through(at, ray.blends);
    }
};

struct BvhRays : IRayTraversal
{
    TraceHit walk(TracedSegment segment, bool any_hit)
    {
        TraceRay ray = { segment.origin, segment.tmin, segment.direction, segment.tmax, segment.blends };
        // Not null pointers, whose constants would ask the device for 64-bit integers.
        SceneBvh scene;
        scene.turn_to(traceInstances[0]);
        return walk_bvh(scene, ray, any_hit);
    }
    bool closest_hit(TracedSegment segment, out RayHit hit)
    {
        TraceHit found = walk(segment, false);
        hit = {};
        if (found.instance == TRACE_NO_HIT)
            return false;
        TraceInstance inst = traceInstances[found.instance];
        TraceTriangle triangle = inst.triangles[found.triangle];
        hit.object = inst.first_object + (triangle.range & ~TRIANGLE_MASKED);
        hit.primitive = triangle.primitive;
        hit.barycentrics = found.barycentrics;
        hit.distance = found.t;
        hit.object_to_world = float3x4(inst.object_to_world[0], inst.object_to_world[1], inst.object_to_world[2]);
        hit.world_to_object = float3x4(inst.world_to_object[0], inst.world_to_object[1], inst.world_to_object[2]);
        // As ray tracing hardware tells the side: in the mesh's own space, whatever its instance mirrors.
        float3 normal = cross(triangle.p1 - triangle.p0, triangle.p2 - triangle.p0);
        hit.front_face = dot(normal, mul((float3x3)hit.world_to_object, segment.direction)) < 0.0;
        return true;
    }
    bool any_hit(TracedSegment segment)
    {
        return walk(segment, true).instance != TRACE_NO_HIT;
    }
};
