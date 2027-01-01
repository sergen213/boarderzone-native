# cmake -DSOURCE=<file.comp> -DDEFINE=<variant or empty> -DVK=<glsl for glslc> -DGL=<string literal> -P
# Replaces the #version line with the version, the variant and the binding macros of each API. #line keeps
# the compilers' line numbers those of the source file.
file(READ ${SOURCE} text)
string(FIND "${text}" "#version 450" at)
if(at EQUAL -1)
    message(FATAL_ERROR "${SOURCE}: kernels start with #version 450")
endif()
string(SUBSTRING "${text}" 0 ${at} head)
string(SUBSTRING "${text}" ${at} -1 tail)
string(FIND "${tail}" "\n" end)
math(EXPR end "${end} + 1")
string(SUBSTRING "${tail}" ${end} -1 tail)
string(REGEX MATCHALL "\n" before "${head}")
list(LENGTH before before)
math(EXPR next "${before} + 2")
if(DEFINE)
    set(DEFINE "#define ${DEFINE} 1\n")
endif()

file(WRITE ${VK} "${head}#version 450
#extension GL_GOOGLE_cpp_style_line_directive : require
${DEFINE}#define BUFFER(n) set = 0, binding = n, std430
#define TEXTURE(n) set = 1, binding = n
#define CONSTANTS layout(push_constant) uniform KernelConstants
#line ${next} \"${SOURCE}\"
${tail}")

file(WRITE ${GL} "R\"HRGLSL(${head}#version 450
${DEFINE}#define BUFFER(n) std430, binding = n
#define TEXTURE(n) binding = n
#define CONSTANTS layout(std140, binding = 0) uniform KernelConstants
#line ${next}
${tail})HRGLSL\"
")
