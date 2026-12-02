#version 440
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o;
layout(binding = 1) uniform sampler2D picture;
layout(binding = 2) uniform sampler2D coordinates;

vec3 colorAt(ivec2 p, ivec2 last)
{
    // Match interpolation of the RGBA8 composition used for DMX, even in a deep composition.
    return floor(clamp(texelFetch(picture, clamp(p, ivec2(0), last), 0).rgb, 0.0, 1.0) * 255.0 + 0.5) / 255.0;
}

void main()
{
    vec2 uv = texelFetch(coordinates, ivec2(v_uv * vec2(textureSize(coordinates, 0))), 0).xy;
    ivec2 size = textureSize(picture, 0);
    vec2 texel = uv * vec2(size) - 0.5;
    ivec2 p = ivec2(floor(texel));
    vec2 f = fract(texel);
    ivec2 last = size - 1;
    vec3 bottom = mix(colorAt(p, last), colorAt(p + ivec2(1, 0), last), f.x);
    vec3 top = mix(colorAt(p + ivec2(0, 1), last), colorAt(p + ivec2(1, 1), last), f.x);
    o = vec4(mix(bottom, top, f.y), 1.0);
}
