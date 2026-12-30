#version 450

void main()
{
#ifdef VULKAN
    int i = gl_VertexIndex;
#else
    int i = gl_VertexID;
#endif
    gl_Position = vec4(i == 1 ? 3.0 : -1.0, i == 2 ? 3.0 : -1.0, 0.0, 1.0);
}
