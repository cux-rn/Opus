#version 440

layout(location = 0) in vec2 vPos;
layout(location = 1) in vec2 vTexCoord;
layout(location = 2) in vec4 vColor;

layout(location = 0) out vec2 fTexCoord;
layout(location = 1) out vec4 fColor;

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
};

void main() {
    fTexCoord = vTexCoord;
    fColor = vColor;
    gl_Position = qt_Matrix * vec4(vPos, 0.0, 1.0);
}
