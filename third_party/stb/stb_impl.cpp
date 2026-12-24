// The stb single-file libraries' implementations.
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#include "stb_image.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

// Dear ImGui's copy; its own instance is private to imgui_draw.cpp.
#define STB_TRUETYPE_IMPLEMENTATION
#include "imstb_truetype.h"
