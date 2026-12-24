import scene_types;
import vertex_pose;

// Poses one mesh a clip moves: its file's vertices, morphed, then skinned, into the buffer every pass draws and traces.

// RigTypes.hpp's structs, which hold OxidANT's parse and pose.
struct RigVertex
{
    float3 position;
    float3 normal;
    float4 tangent;
    uint2 joints; // four 16-bit indices, the first in x's low half
    float4 weights;
};

struct RigDelta
{
    float3 position;
    float3 normal;
    float3 tangent;
};

struct PoseWeight
{
    uint target;
    float weight;
};

struct PoseMatrix
{
    float4 rows[3];
};

// Hand-mirrored by PushConstantPose.hpp; every address starts at the mesh's own first element.
struct PushConstantPose
{
    uint64_t rig_vertices;
    uint64_t rig_deltas;
    uint64_t matrices;
    uint64_t weights;
    uint64_t vertices;
    uint64_t last_positions;
    uint vertex_count;
    uint weight_count;
    uint first_vertex; // of this dispatch: a mesh past one dispatch's reach takes several
};

[[vk::push_constant]] PushConstantPose pc_pose;

float4x4 pose_matrix(uint index)
{
    PoseMatrix m = ((PoseMatrix*)pc_pose.matrices)[index];
    return float4x4(m.rows[0], m.rows[1], m.rows[2], float4(0.0, 0.0, 0.0, 1.0));
}

// Matrix 0 is for a vertex no joint moves; joint j's is the one 1 + j after it.
float4x4 vertex_matrix(RigVertex vertex)
{
    if (!is_weighted(vertex.weights))
        return pose_matrix(0u);
    return blend_joints(pose_matrix(1u + (vertex.joints.x & 0xFFFFu)), pose_matrix(1u + (vertex.joints.x >> 16u)),
        pose_matrix(1u + (vertex.joints.y & 0xFFFFu)), pose_matrix(1u + (vertex.joints.y >> 16u)), vertex.weights);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void pose_main(uint3 tid : SV_DispatchThreadID)
{
    uint index = pc_pose.first_vertex + tid.x;
    if (index >= pc_pose.vertex_count)
        return;
    RigVertex vertex = ((RigVertex*)pc_pose.rig_vertices)[index];

    // glTF morphs before it skins, normals and tangents by deltas of their own.
    for (uint i = 0u; i < pc_pose.weight_count; i++)
    {
        PoseWeight morph = ((PoseWeight*)pc_pose.weights)[i];
        RigDelta delta = ((RigDelta*)pc_pose.rig_deltas)[morph.target * pc_pose.vertex_count + index];
        vertex.position += morph.weight * delta.position;
        vertex.normal += morph.weight * delta.normal;
        vertex.tangent.xyz += morph.weight * delta.tangent;
    }

    float4x4 model = vertex_matrix(vertex);
    Vertices* posed = (Vertices*)pc_pose.vertices;
    // For the motion picture, before the new pose takes its place.
    ((float3*)pc_pose.last_positions)[index] = posed->v[index].position;
    posed->v[index].position = mul(model, float4(vertex.position, 1.0)).xyz;
    posed->v[index].normal = posed_normal((float3x3)model, vertex.normal);
    posed->v[index].tangent = posed_tangent((float3x3)model, vertex.tangent);
}
