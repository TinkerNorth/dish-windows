#version 440

layout(location = 0) in vec2 vTexCoord;
layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    float uIsP010;
    float uPad0;
    float uPad1;
};

layout(binding = 1) uniform sampler2D yTex;
layout(binding = 2) uniform sampler2D uvTex;

void main() {
    // BT.709 limited-range (studio swing) Y'CbCr -> R'G'B':
    //   8-bit NV12:  Y in [16/255, 235/255], Cb/Cr centered at 128/255 (span 224)
    //   10-bit P010: top 10 bits of 16-bit UNORM (shifted left by 6 bits),
    //                Y in [64*64/65535, 940*64/65535], Cb/Cr centered at 512*64/65535
    float yRaw = texture(yTex, vTexCoord).r;
    vec2 uvRaw = texture(uvTex, vTexCoord).rg;

    float yMin = mix(16.0 / 255.0, 4096.0 / 65535.0, uIsP010);
    float yScale = mix(255.0 / 219.0, 65535.0 / 56064.0, uIsP010);
    float uvMid = mix(128.0 / 255.0, 32768.0 / 65535.0, uIsP010);
    float uvScale = mix(255.0 / 224.0, 65535.0 / 57344.0, uIsP010);

    float y = clamp((yRaw - yMin) * yScale, 0.0, 1.0);
    vec2 uv = (uvRaw - vec2(uvMid)) * uvScale;

    float r = y + 1.5748 * uv.y;
    float g = y - 0.187324 * uv.x - 0.468124 * uv.y;
    float b = y + 1.8556 * uv.x;

    vec3 rgb = clamp(vec3(r, g, b), 0.0, 1.0);
    fragColor = vec4(rgb * qt_Opacity, qt_Opacity);
}
