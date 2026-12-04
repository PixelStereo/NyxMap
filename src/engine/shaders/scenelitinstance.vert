#version 440
// Lit instances without vertex deformation. The shared Place block supplies camera and UV settings.
layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec3 a_n;
layout(location = 2) in vec2 a_uv;
layout(location = 3) in vec4 a_model0;
layout(location = 4) in vec4 a_model1;
layout(location = 5) in vec4 a_model2;
layout(location = 6) in vec4 a_model3;
layout(location = 0) out vec3 v_pos;
layout(location = 1) out vec3 v_n;
layout(location = 2) out vec2 v_uv;
layout(location = 3) out vec3 v_basePos;
layout(location = 4) out float v_heightScale;
layout(location = 5) out vec2 v_heightSlope;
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
    mat4 model = mat4(a_model0, a_model1, a_model2, a_model3);
    mat3 normal = transpose(inverse(mat3(model)));
    vec4 world = model * vec4(a_pos, 1.0);
    v_pos = world.xyz;
    v_n = normal * a_n;
    v_uv = a_uv * u_tiling.xy;
    v_basePos = world.xyz;
    v_heightScale = 1.0 / max(length(normal * normalize(a_n)), 1e-8);
    v_heightSlope = vec2(0.0);
    gl_Position = u_proj * u_view * world;
}
