// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

/* Contexts of a chosen version, pixel formats asked for by their attributes, and the calls that came after OpenGL 3.3, as games of the last
 * fifteen years use them, beside the names with a vendor's suffix that older ones ask for. Every line that fails says so. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <GL/gl.h>
#include <GL/glext.h>
#include <GL/wglext.h>
#include <stddef.h>
#include <stdint.h>

static unsigned failures, checks;

static void say(const char *text)
{
	DWORD written;
	WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), text, lstrlenA(text), &written, NULL);
}

static void check(int holds, const char *what)
{
	++checks;
	if (holds) return;
	++failures;
	char line[256];
	wsprintfA(line, "FAIL %s (error %x)\r\n", what, (unsigned)GetLastError());
	say(line);
}

/* Whether a list of names separated by spaces has one. */
static int listed(const char *list, const char *name)
{
	const int size = lstrlenA(name);
	for (const char *at = list; at && *at; ++at) {
		int same = 0;
		while (same < size && at[same] == name[same]) ++same;
		if (same == size && (at[size] == ' ' || !at[size]) && (at == list || at[-1] == ' ')) return 1;
		while (*at && *at != ' ') ++at;
		if (!*at) break;
	}
	return 0;
}

#define CALL(type, name) type name = (type)(void *)wglGetProcAddress(#name); check(name != NULL, #name)

static unsigned messages;
static const void *told;

static void APIENTRY message(GLenum source, GLenum type, GLuint id, GLenum severity, GLsizei length, const GLchar *text, const void *parameter)
{
	(void)id;
	(void)severity;
	if (source == GL_DEBUG_SOURCE_API && type == GL_DEBUG_TYPE_ERROR && length == lstrlenA(text)) ++messages;
	told = parameter;
}

static void formats(HDC dc, int *chosen)
{
	CALL(PFNWGLGETEXTENSIONSSTRINGARBPROC, wglGetExtensionsStringARB);
	const char *extensions = wglGetExtensionsStringARB(dc);
	check(listed(extensions, "WGL_ARB_pixel_format") && listed(extensions, "WGL_ARB_create_context_profile") &&
		listed(extensions, "WGL_ARB_make_current_read"), "the extensions of WGL");
	CALL(PFNWGLCHOOSEPIXELFORMATARBPROC, wglChoosePixelFormatARB);
	CALL(PFNWGLGETPIXELFORMATATTRIBIVARBPROC, wglGetPixelFormatAttribivARB);
	CALL(PFNWGLGETPIXELFORMATATTRIBFVARBPROC, wglGetPixelFormatAttribfvARB);
	const int wanted[] = {WGL_DRAW_TO_WINDOW_ARB, 1, WGL_SUPPORT_OPENGL_ARB, 1, WGL_DOUBLE_BUFFER_ARB, 1, WGL_PIXEL_TYPE_ARB, WGL_TYPE_RGBA_ARB,
		WGL_ACCELERATION_ARB, WGL_FULL_ACCELERATION_ARB, WGL_COLOR_BITS_ARB, 24, WGL_DEPTH_BITS_ARB, 24, WGL_STENCIL_BITS_ARB, 8, 0};
	int list[8] = {0};
	UINT count = 0;
	check(wglChoosePixelFormatARB(dc, wanted, NULL, 8, list, &count) && count >= 1 && list[0] == 1, "the plain format comes first");
	const int number = WGL_NUMBER_PIXEL_FORMATS_ARB;
	int all = 0;
	check(wglGetPixelFormatAttribivARB(dc, 0, 0, 1, &number, &all) && all >= (int)count && all == DescribePixelFormat(dc, 1, 0, NULL),
		"the number of formats");
	const int asked[] = {WGL_RED_BITS_ARB, WGL_DEPTH_BITS_ARB, WGL_SAMPLES_ARB, WGL_STEREO_ARB};
	int values[4] = {-1, -1, -1, -1};
	FLOAT fractions[4] = {-1, -1, -1, -1};
	check(wglGetPixelFormatAttribivARB(dc, list[0], 0, 4, asked, values) && values[0] == 8 && values[1] >= 24 && !values[2] && !values[3],
		"the attributes of a format");
	check(wglGetPixelFormatAttribfvARB(dc, list[0], 0, 4, asked, fractions) && fractions[0] == 8 && !fractions[2], "the same as fractions");
	const int unknown = 0x7fff;
	check(!wglGetPixelFormatAttribivARB(dc, list[0], 0, 1, &unknown, values), "an unknown attribute");
	const int samples[] = {WGL_SAMPLE_BUFFERS_ARB, 1, WGL_SAMPLES_ARB, 4, 0};
	*chosen = list[0];
	if (wglChoosePixelFormatARB(dc, samples, NULL, 8, list, &count) && count) {
		check(wglGetPixelFormatAttribivARB(dc, list[0], 0, 4, asked, values) && values[2] >= 4, "a format with samples");
		*chosen = list[0];
	}
	const int impossible[] = {WGL_STEREO_ARB, 1, 0};
	check(wglChoosePixelFormatARB(dc, impossible, NULL, 8, list, &count) && !count, "no format in stereo");
}

/* The names old games ask for. */
static void old_names(void)
{
	const char *extensions = (const char *)glGetString(GL_EXTENSIONS);
	check(listed(extensions, "GL_ARB_vertex_buffer_object") && listed(extensions, "GL_ARB_multitexture"), "the extensions of old games");
	check(!listed(extensions, "GL_EXT_memory_object_fd"), "extensions about the host's files");
	CALL(PFNGLACTIVETEXTUREARBPROC, glActiveTextureARB);
	CALL(PFNGLMULTITEXCOORD2FARBPROC, glMultiTexCoord2fARB);
	CALL(PFNGLGENBUFFERSARBPROC, glGenBuffersARB);
	CALL(PFNGLBINDBUFFERARBPROC, glBindBufferARB);
	CALL(PFNGLBUFFERDATAARBPROC, glBufferDataARB);
	CALL(PFNGLMAPBUFFERARBPROC, glMapBufferARB);
	CALL(PFNGLUNMAPBUFFERARBPROC, glUnmapBufferARB);
	CALL(PFNGLDELETEBUFFERSARBPROC, glDeleteBuffersARB);
	CALL(PFNGLCREATESHADEROBJECTARBPROC, glCreateShaderObjectARB);
	CALL(PFNGLSHADERSOURCEARBPROC, glShaderSourceARB);
	CALL(PFNGLCOMPILESHADERARBPROC, glCompileShaderARB);
	CALL(PFNGLGETOBJECTPARAMETERIVARBPROC, glGetObjectParameterivARB);
	CALL(PFNGLDELETEOBJECTARBPROC, glDeleteObjectARB);
	CALL(PFNGLGENFRAMEBUFFERSEXTPROC, glGenFramebuffersEXT);
	CALL(PFNGLBINDFRAMEBUFFEREXTPROC, glBindFramebufferEXT);
	CALL(PFNGLGENPROGRAMSARBPROC, glGenProgramsARB);
	CALL(PFNGLBINDPROGRAMARBPROC, glBindProgramARB);
	CALL(PFNGLPROGRAMSTRINGARBPROC, glProgramStringARB);
	CALL(PFNGLPROGRAMENVPARAMETER4FVARBPROC, glProgramEnvParameter4fvARB);
	CALL(PFNGLGETPROGRAMENVPARAMETERFVARBPROC, glGetProgramEnvParameterfvARB);
	if (failures) return;
	glActiveTextureARB(GL_TEXTURE1_ARB);
	GLint unit = 0;
	glGetIntegerv(GL_ACTIVE_TEXTURE, &unit);
	glActiveTextureARB(GL_TEXTURE0_ARB);
	check(unit == GL_TEXTURE1, "glActiveTextureARB");
	glMultiTexCoord2fARB(GL_TEXTURE0_ARB, .25f, .5f);
	GLfloat place[4] = {0};
	glGetFloatv(GL_CURRENT_TEXTURE_COORDS, place);
	check(place[0] == .25f && place[1] == .5f, "glMultiTexCoord2fARB");
	GLuint buffer = 0;
	static const unsigned char bytes[] = {1, 2, 3, 4};
	glGenBuffersARB(1, &buffer);
	glBindBufferARB(GL_ARRAY_BUFFER_ARB, buffer);
	glBufferDataARB(GL_ARRAY_BUFFER_ARB, sizeof(bytes), bytes, GL_STATIC_DRAW_ARB);
	const unsigned char *mapped = glMapBufferARB(GL_ARRAY_BUFFER_ARB, GL_READ_ONLY_ARB);
	check(buffer && mapped && mapped[0] == 1 && mapped[3] == 4 && glUnmapBufferARB(GL_ARRAY_BUFFER_ARB), "glMapBufferARB");
	glBindBufferARB(GL_ARRAY_BUFFER_ARB, 0);
	glDeleteBuffersARB(1, &buffer);
	const GLhandleARB shader = glCreateShaderObjectARB(GL_VERTEX_SHADER_ARB);
	const char *source = "void main() { gl_Position = ftransform(); }";
	glShaderSourceARB(shader, 1, &source, NULL);
	glCompileShaderARB(shader);
	GLint compiled[2] = {0, 77};
	glGetObjectParameterivARB(shader, GL_OBJECT_COMPILE_STATUS_ARB, compiled);
	check(compiled[0] == 1 && compiled[1] == 77, "glCompileShaderARB");
	glDeleteObjectARB(shader);
	GLuint frame = 0;
	glGenFramebuffersEXT(1, &frame);
	glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, frame);
	glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);
	static const char program[] = "!!ARBvp1.0\nMOV result.position, vertex.position;\nMOV result.color, program.env[1];\nEND";
	GLuint name = 0;
	glGenProgramsARB(1, &name);
	glBindProgramARB(GL_VERTEX_PROGRAM_ARB, name);
	glProgramStringARB(GL_VERTEX_PROGRAM_ARB, GL_PROGRAM_FORMAT_ASCII_ARB, sizeof(program) - 1, program);
	static const GLfloat colour[4] = {.125f, .25f, .5f, 1};
	GLfloat kept[5] = {0, 0, 0, 0, 77};
	glProgramEnvParameter4fvARB(GL_VERTEX_PROGRAM_ARB, 1, colour);
	glGetProgramEnvParameterfvARB(GL_VERTEX_PROGRAM_ARB, 1, kept);
	check(kept[0] == .125f && kept[3] == 1 && kept[4] == 77, "glProgramEnvParameter4fvARB");
	glBindProgramARB(GL_VERTEX_PROGRAM_ARB, 0);
	check(frame && name && !glGetError(), "the calls of old games");
}
