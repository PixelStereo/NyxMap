#version 440
// Depth and shadow draws for repeated meshes without vertex deformation.
layout(location = 0) in vec3 a_pos;
layout(location = 3) in vec4 a_model0;
layout(location = 4) in vec4 a_model1;
layout(location = 5) in vec4 a_model2;
layout(location = 6) in vec4 a_model3;
layout(location = 0) out vec3 v_pos;
layout(std140, binding = 0) uniform Place {
    mat4 u_model;
    mat4 u_view;
    mat4 u_proj;
    mat3 u_normal;
    vec4 u_tiling;     // x, y: the UV tiling; z: the displacement's amount; w: its middle
    ivec4 u_ints;      // x: hasDisp; y: shading; z: dispTopology; w: the shape FX's count
    int u_fxKind[8];   // its shape FX, in the order they move its points
    vec4 u_fxA[8];
    vec4 u_fxB[8];
    vec4 u_fxCenter4;  // of its bounds: what Twist, Taper, Wave and Noise measure against
    vec4 u_fxSize4;
    vec4 u_base;       // the material
    vec4 u_emissive4;  // xyz: emission; w: the alpha cut-off
    ivec4 u_flags;     // x: hasTex; y: layerTex; z: alphaMode; w: unlit
    vec4 u_ink;        // the plain look's colour
    vec4 u_mat0;       // metal, rough, dielectric (reflectance at 0), normalScale
    vec4 u_mat1;       // aoStrength
    ivec4 u_has;       // roughness, metal, normal, occlusion maps
    ivec4 u_has2;      // emission map
    vec4 u_roughCh;    // the channel of the roughness map, metal map
    vec4 u_metalCh;
};
void main() {
    vec4 world = mat4(a_model0, a_model1, a_model2, a_model3) * vec4(a_pos, 1.0);
    v_pos = world.xyz;
    gl_Position = u_proj * u_view * world;
}
