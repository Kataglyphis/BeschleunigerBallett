// Where a draw puts its vertices: at the model's matrix, or for a shared mesh at one of its places before it.

// One place, the top three rows of its matrix; Model::setInstances writes them.
struct InstanceRows
{
    float4 row0;
    float4 row1;
    float4 row2;
};

// `instance` is SV_VulkanInstanceID: SV_InstanceID subtracts BaseInstance, which needs draw parameters v3dv lacks.
float4x4 placed_model(float4x4 model, uint instanced, InstanceRows* instances, uint instance)
{
    if (instanced == 0) return model;
    InstanceRows place = instances[instance];
    return mul(model, float4x4(place.row0, place.row1, place.row2, float4(0.0, 0.0, 0.0, 1.0)));
}
