// Clears the enabled color channels of an EFB rectangle.
#version 450

layout(push_constant) uniform Clear {
    vec4 color;
} p;

layout(location = 0) out vec4 o_color;

void main() {
    o_color = p.color;
}
