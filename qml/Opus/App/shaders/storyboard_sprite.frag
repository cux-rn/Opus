#version 440

layout(location = 0) in vec2 fTexCoord;
layout(location = 1) in vec4 fColor;

layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
};

layout(binding = 1) uniform sampler2D source;

void main() {
    vec4 tex = texture(source, fTexCoord);
    // fColor packs (r * opacity, g * opacity, b * opacity, additive ? 0.0 : opacity).
    // With premultiplied textures under SrcOver (One, OneMinusSrcAlpha):
    //   normal:   out = tex.rgb * rgb * op + dst * (1 - tex.a * op)
    //   additive: out = tex.rgb * rgb * op + dst * (1 - 0) = tex.rgb * rgb * op + dst
    fragColor = vec4(tex.rgb * fColor.rgb, tex.a * fColor.a) * qt_Opacity;
}
