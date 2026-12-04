#version 440

layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    float uWidth;
    float uHeight;
    float uRadius;
};

layout(binding = 1) uniform sampler2D uSource;

void main() {
    vec2 size = max(vec2(uWidth, uHeight), vec2(1.0));
    vec2 halfSize = size * 0.5;
    vec2 p = (qt_TexCoord0 - 0.5) * size;
    float r = clamp(uRadius, 0.0, min(halfSize.x, halfSize.y));

    vec2 q = abs(p) - (halfSize - vec2(r));
    float dist = length(max(q, vec2(0.0))) + min(max(q.x, q.y), 0.0) - r;
    float mask = 1.0 - smoothstep(-0.75, 0.75, dist);

    vec4 tex = texture(uSource, qt_TexCoord0);
    fragColor = tex * (mask * qt_Opacity);
}
