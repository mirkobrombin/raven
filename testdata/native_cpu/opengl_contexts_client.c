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

static void computed(void)
{
	CALL(PFNGLCREATESHADERPROGRAMVPROC, glCreateShaderProgramv);
	CALL(PFNGLGETPROGRAMIVPROC, glGetProgramiv);
	CALL(PFNGLUSEPROGRAMPROC, glUseProgram);
	CALL(PFNGLDISPATCHCOMPUTEPROC, glDispatchCompute);
	CALL(PFNGLMEMORYBARRIERPROC, glMemoryBarrier);
	CALL(PFNGLCREATEBUFFERSPROC, glCreateBuffers);
	CALL(PFNGLNAMEDBUFFERSTORAGEPROC, glNamedBufferStorage);
	CALL(PFNGLMAPNAMEDBUFFERRANGEPROC, glMapNamedBufferRange);
	CALL(PFNGLUNMAPNAMEDBUFFERPROC, glUnmapNamedBuffer);
	CALL(PFNGLBINDBUFFERSRANGEPROC, glBindBuffersRange);
	CALL(PFNGLFENCESYNCPROC, glFenceSync);
	CALL(PFNGLCLIENTWAITSYNCPROC, glClientWaitSync);
	CALL(PFNGLDELETESYNCPROC, glDeleteSync);
	CALL(PFNGLPROGRAMUNIFORM2UIPROC, glProgramUniform2ui);
	CALL(PFNGLGETNAMEDBUFFERPARAMETERI64VPROC, glGetNamedBufferParameteri64v);
	CALL(PFNGLOBJECTLABELPROC, glObjectLabel);
	CALL(PFNGLGETOBJECTLABELPROC, glGetObjectLabel);
	CALL(PFNGLPROGRAMUNIFORM1DPROC, glProgramUniform1d);
	if (failures) return;
	const char *source[] = {"#version 450\n", "layout(local_size_x = 4) in; layout(std430, binding = 0) buffer Data { uint values[]; };\n"
		"layout(location = 0) uniform uvec2 rule; layout(location = 1) uniform double scale;\n"
		"void main() { uint i = gl_GlobalInvocationID.x; values[i] = values[i] * rule.x + rule.y + uint(scale); }\n"};
	const GLuint program = glCreateShaderProgramv(GL_COMPUTE_SHADER, 2, source);
	GLint linked = 0;
	glGetProgramiv(program, GL_LINK_STATUS, &linked);
	check(program && linked, "a compute program");
	GLuint buffer = 0;
	const GLbitfield access = GL_MAP_READ_BIT | GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
	glCreateBuffers(1, &buffer);
	glNamedBufferStorage(buffer, 8 * sizeof(GLuint), NULL, access);
	volatile GLuint *values = glMapNamedBufferRange(buffer, 0, 8 * sizeof(GLuint), access);
	check(values != NULL, "a lasting mapping");
	if (!values) return;
	const GLintptr offset = 0;
	const GLsizeiptr size = 8 * sizeof(GLuint);
	glBindBuffersRange(GL_SHADER_STORAGE_BUFFER, 0, 1, &buffer, &offset, &size);
	glUseProgram(program);
	glProgramUniform2ui(program, 0, 3, 5);
	glProgramUniform1d(program, 1, 2.0);
	/* The buffer stays mapped while the program writes it, the shader works on it and the program reads it again. */
	int right = 1;
	for (GLuint round = 1; round <= 3; ++round) {
		for (GLuint index = 0; index < 8; ++index) values[index] = index * round;
		glDispatchCompute(2, 1, 1);
		glMemoryBarrier(GL_CLIENT_MAPPED_BUFFER_BARRIER_BIT);
		const GLsync sync = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
		const GLenum waited = glClientWaitSync(sync, GL_SYNC_FLUSH_COMMANDS_BIT, 5000000000ull);
		glDeleteSync(sync);
		right = right && (waited == GL_ALREADY_SIGNALED || waited == GL_CONDITION_SATISFIED);
		for (GLuint index = 0; index < 8; ++index) right = right && values[index] == index * round * 3 + 7;
	}
	check(right, "a buffer mapped while it is used");
	GLint64 length = 0;
	glGetNamedBufferParameteri64v(buffer, GL_BUFFER_MAP_LENGTH, &length);
	check(length == size, "the length of a mapping");
	glObjectLabel(GL_BUFFER, buffer, -1, "the values");
	char label[32];
	GLsizei written = 0;
	glGetObjectLabel(GL_BUFFER, buffer, sizeof(label), &written, label);
	check(written == 10 && !lstrcmpA(label, "the values"), "a label");
	check(glUnmapNamedBuffer(buffer), "the end of a mapping");
	check(!glGetError(), "the calls of OpenGL 4");
}

static void modern(HDC dc)
{
	CALL(PFNWGLCREATECONTEXTATTRIBSARBPROC, wglCreateContextAttribsARB);
	CALL(PFNWGLMAKECONTEXTCURRENTARBPROC, wglMakeContextCurrentARB);
	CALL(PFNWGLGETCURRENTREADDCARBPROC, wglGetCurrentReadDCARB);
	const HGLRC old = wglGetCurrentContext();
	const int impossible[] = {WGL_CONTEXT_MAJOR_VERSION_ARB, 9, WGL_CONTEXT_MINOR_VERSION_ARB, 1, 0};
	check(!wglCreateContextAttribsARB(dc, NULL, impossible) && GetLastError() == (0xc0070000 | ERROR_INVALID_VERSION_ARB), "OpenGL 9.1");
	const int nobody[] = {WGL_CONTEXT_MAJOR_VERSION_ARB, 3, WGL_CONTEXT_MINOR_VERSION_ARB, 2, WGL_CONTEXT_PROFILE_MASK_ARB, 0x10, 0};
	check(!wglCreateContextAttribsARB(dc, NULL, nobody) && GetLastError() == (0xc0070000 | ERROR_INVALID_PROFILE_ARB), "an unknown profile");
	const int core[] = {WGL_CONTEXT_MAJOR_VERSION_ARB, 4, WGL_CONTEXT_MINOR_VERSION_ARB, 5, WGL_CONTEXT_PROFILE_MASK_ARB,
		WGL_CONTEXT_CORE_PROFILE_BIT_ARB, WGL_CONTEXT_FLAGS_ARB, WGL_CONTEXT_DEBUG_BIT_ARB, 0};
	const HGLRC context = wglCreateContextAttribsARB(dc, old, core);
	check(context != NULL, "a context of OpenGL 4.5");
	if (!context) return;
	check(wglMakeContextCurrentARB(dc, dc, context) && wglGetCurrentContext() == context && wglGetCurrentReadDCARB() == dc, "making it current");
	GLint profile = 0, major = 0, count = 0;
	glGetIntegerv(GL_CONTEXT_PROFILE_MASK, &profile);
	glGetIntegerv(GL_MAJOR_VERSION, &major);
	glGetIntegerv(GL_NUM_EXTENSIONS, &count);
	check(profile == GL_CONTEXT_CORE_PROFILE_BIT && major == 4 && count > 20, "its version and profile");
	CALL(PFNGLGETSTRINGIPROC, glGetStringi);
	int named = 0;
	for (GLint index = 0; index < count; ++index) {
		const char *extension = (const char *)glGetStringi(GL_EXTENSIONS, index);
		if (extension && !lstrcmpA(extension, "GL_ARB_compute_shader")) named = 1;
	}
	check(named && !glGetStringi(GL_EXTENSIONS, count) && glGetError() == GL_INVALID_VALUE, "its extensions one by one");
	CALL(PFNGLDEBUGMESSAGECALLBACKPROC, glDebugMessageCallback);
	CALL(PFNGLDEBUGMESSAGEINSERTPROC, glDebugMessageInsert);
	glEnable(GL_DEBUG_OUTPUT_SYNCHRONOUS);
	glDebugMessageCallback(message, &messages);
	/* Messages of low severity are off until the program asks for them. */
	glDebugMessageInsert(GL_DEBUG_SOURCE_APPLICATION, GL_DEBUG_TYPE_MARKER, 1, GL_DEBUG_SEVERITY_LOW, -1, "a mark");
	check(!told, "a message of low severity");
	glDebugMessageInsert(GL_DEBUG_SOURCE_APPLICATION, GL_DEBUG_TYPE_MARKER, 1, GL_DEBUG_SEVERITY_MEDIUM, -1, "a mark");
	check(told == &messages, "a message of the program's own");
	glEnable(0x7fff);
	check(glGetError() == GL_INVALID_ENUM && messages >= 1, "a message about an error");
	void *listener = NULL;
	glGetPointerv(GL_DEBUG_CALLBACK_FUNCTION, &listener);
	check(listener == (void *)message, "the function that gets them");
	glDebugMessageCallback(NULL, NULL);
	computed();
	check(wglMakeCurrent(dc, old) && wglDeleteContext(context), "the end of it");
}

static HDC window_with(HWND *window, int format)
{
	*window = CreateWindowExA(0, "STATIC", "OpenGL contexts", WS_POPUP, 0, 0, 64, 64, NULL, NULL, NULL, NULL);
	HDC dc = GetDC(*window);
	PIXELFORMATDESCRIPTOR descriptor = {0};
	descriptor.nSize = sizeof(descriptor);
	descriptor.nVersion = 1;
	descriptor.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
	if (!format) format = ChoosePixelFormat(dc, &descriptor);
	check(DescribePixelFormat(dc, format, sizeof(descriptor), &descriptor) >= format && SetPixelFormat(dc, format, &descriptor), "a pixel format");
	return dc;
}

void raven_entry(void)
{
	HWND first, second;
	int chosen = 1;
	HDC dc = window_with(&first, 0);
	const HGLRC plain = wglCreateContext(dc);
	check(plain && wglMakeCurrent(dc, plain), "a plain context");
	formats(dc, &chosen);
	old_names();
	HDC other = window_with(&second, chosen);
	if (chosen != 1) check(!wglMakeCurrent(other, plain), "a window with another format");
	const HGLRC context = wglCreateContext(other);
	check(context && wglMakeCurrent(other, context), "a context of the chosen format");
	GLint samples = 0;
	glGetIntegerv(GL_SAMPLES, &samples);
	check(chosen == 1 || samples >= 4, "the samples of the window");
	modern(other);
	check(wglMakeCurrent(NULL, NULL) && wglDeleteContext(context) && wglDeleteContext(plain), "the end");
	DestroyWindow(second);
	DestroyWindow(first);
	char line[64];
	wsprintfA(line, failures ? "%u of %u checks failed\r\n" : "%u of %u checks passed\r\n", failures ? failures : checks, checks);
	say(line);
	ExitProcess(failures ? 1 : 0);
}
