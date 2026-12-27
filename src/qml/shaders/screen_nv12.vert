#version 440

layout(location = 0) in vec4 aVertex;
layout(location = 1) in vec2 aTexCoord;

layout(location = 0) out vec2 vTexCoord;

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    float uIsP010;
    float uRenderMode;
    float uPad0;
};

void main() {
    vTexCoord = aTexCoord;
    gl_Position = qt_Matrix * aVertex;
}
