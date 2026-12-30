/* What OpenGL and Direct3D draw into the same objects, through WGL_NV_DX_interop: a texture both ways, a renderbuffer, a buffer and a
 * surface of Direct3D 9. The exit code is the line of the first check that failed. */
#define COBJMACROS
#define CINTERFACE
#define INITGUID
#include <windows.h>
#include <d3d11.h>
#include <d3d9.h>
#include <GL/gl.h>
#include <GL/glext.h>
#include <GL/wglext.h>

#define CHECK(holds) do { if (!(holds)) return __LINE__; } while (0)

static PFNWGLDXOPENDEVICENVPROC open_device;
static PFNWGLDXCLOSEDEVICENVPROC close_device;
static PFNWGLDXREGISTEROBJECTNVPROC register_object;
static PFNWGLDXUNREGISTEROBJECTNVPROC unregister_object;
static PFNWGLDXOBJECTACCESSNVPROC object_access;
static PFNWGLDXLOCKOBJECTSNVPROC lock_objects;
static PFNWGLDXUNLOCKOBJECTSNVPROC unlock_objects;
static PFNGLGENFRAMEBUFFERSPROC make_frames;
static PFNGLBINDFRAMEBUFFERPROC bind_frame;
static PFNGLFRAMEBUFFERTEXTURE2DPROC frame_texture;
static PFNGLFRAMEBUFFERRENDERBUFFERPROC frame_render;
static PFNGLGENRENDERBUFFERSPROC make_renders;
static PFNGLGENBUFFERSPROC make_buffers;
static PFNGLBINDBUFFERPROC bind_buffer;
static PFNGLGETBUFFERSUBDATAPROC read_buffer;
static PFNGLBUFFERSUBDATAPROC write_buffer;

static ID3D11Device *device;
static ID3D11DeviceContext *context;

static int find_calls(HDC dc)
{
	const PFNWGLGETEXTENSIONSSTRINGARBPROC extensions = (PFNWGLGETEXTENSIONSSTRINGARBPROC)wglGetProcAddress("wglGetExtensionsStringARB");
	const char *list;
	CHECK(extensions && (list = extensions(dc)));
	while (*list && !(list[0] == 'D' && list[1] == 'X' && list[2] == '_'))
		++list;
	CHECK(*list);
	CHECK((open_device = (PFNWGLDXOPENDEVICENVPROC)wglGetProcAddress("wglDXOpenDeviceNV")));
	CHECK((close_device = (PFNWGLDXCLOSEDEVICENVPROC)wglGetProcAddress("wglDXCloseDeviceNV")));
	CHECK((register_object = (PFNWGLDXREGISTEROBJECTNVPROC)wglGetProcAddress("wglDXRegisterObjectNV")));
	CHECK((unregister_object = (PFNWGLDXUNREGISTEROBJECTNVPROC)wglGetProcAddress("wglDXUnregisterObjectNV")));
	CHECK((object_access = (PFNWGLDXOBJECTACCESSNVPROC)wglGetProcAddress("wglDXObjectAccessNV")));
	CHECK((lock_objects = (PFNWGLDXLOCKOBJECTSNVPROC)wglGetProcAddress("wglDXLockObjectsNV")));
	CHECK((unlock_objects = (PFNWGLDXUNLOCKOBJECTSNVPROC)wglGetProcAddress("wglDXUnlockObjectsNV")));
	CHECK(wglGetProcAddress("wglDXSetResourceShareHandleNV") && !wglGetProcAddress("wglDXNothingNV"));
	make_frames = (PFNGLGENFRAMEBUFFERSPROC)wglGetProcAddress("glGenFramebuffers");
	bind_frame = (PFNGLBINDFRAMEBUFFERPROC)wglGetProcAddress("glBindFramebuffer");
	frame_texture = (PFNGLFRAMEBUFFERTEXTURE2DPROC)wglGetProcAddress("glFramebufferTexture2D");
	frame_render = (PFNGLFRAMEBUFFERRENDERBUFFERPROC)wglGetProcAddress("glFramebufferRenderbuffer");
	make_renders = (PFNGLGENRENDERBUFFERSPROC)wglGetProcAddress("glGenRenderbuffers");
	make_buffers = (PFNGLGENBUFFERSPROC)wglGetProcAddress("glGenBuffers");
	bind_buffer = (PFNGLBINDBUFFERPROC)wglGetProcAddress("glBindBuffer");
	read_buffer = (PFNGLGETBUFFERSUBDATAPROC)wglGetProcAddress("glGetBufferSubData");
	write_buffer = (PFNGLBUFFERSUBDATAPROC)wglGetProcAddress("glBufferSubData");
	CHECK(make_frames && bind_frame && frame_texture && frame_render && make_renders && make_buffers && bind_buffer && read_buffer && write_buffer);
	return 0;
}

/* One pixel of a texture of Direct3D 11. */
static DWORD direct_pixel(ID3D11Texture2D *texture, UINT x, UINT y)
{
	D3D11_TEXTURE2D_DESC about;
	D3D11_MAPPED_SUBRESOURCE mapped;
	ID3D11Texture2D *copy;
	DWORD pixel;
	ID3D11Texture2D_GetDesc(texture, &about);
	about.Usage = D3D11_USAGE_STAGING;
	about.BindFlags = about.MiscFlags = 0;
	about.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	if (FAILED(ID3D11Device_CreateTexture2D(device, &about, NULL, &copy)))
		return 1;
	ID3D11DeviceContext_CopyResource(context, (ID3D11Resource *)copy, (ID3D11Resource *)texture);
	if (FAILED(ID3D11DeviceContext_Map(context, (ID3D11Resource *)copy, 0, D3D11_MAP_READ, 0, &mapped)))
		return 2;
	pixel = *(const DWORD *)((const BYTE *)mapped.pData + y * mapped.RowPitch + x * 4);
	ID3D11DeviceContext_Unmap(context, (ID3D11Resource *)copy, 0);
	ID3D11Texture2D_Release(copy);
	return pixel;
}

static DWORD gl_pixel(int x, int y)
{
	DWORD pixel = 0;
	glReadPixels(x, y, 1, 1, GL_BGRA, GL_UNSIGNED_BYTE, &pixel);
	return pixel;
}

/* A blue texture whose first row of Direct3D is green. */
static ID3D11Texture2D *make_texture(void)
{
	static const D3D11_TEXTURE2D_DESC about = {40, 30, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
	static DWORD pixels[30][40];
	const D3D11_SUBRESOURCE_DATA start = {pixels, sizeof pixels[0], 0};
	ID3D11Texture2D *made = NULL;
	int x, y;
	for (y = 0; y < 30; ++y)
		for (x = 0; x < 40; ++x)
			pixels[y][x] = y ? 0xff0000ff : 0xff00ff00;
	ID3D11Device_CreateTexture2D(device, &about, &start, &made);
	return made;
}

static int share_pictures(HANDLE shared, GLenum type)
{
	ID3D11Texture2D *const texture = make_texture();
	GLuint name = 0, frame = 0;
	HANDLE object, twice[2];
	CHECK(texture);
	make_frames(1, &frame);
	if (type == GL_RENDERBUFFER)
		make_renders(1, &name);
	else
		glGenTextures(1, &name);
	CHECK(!register_object(shared, texture, name, GL_TEXTURE_3D, WGL_ACCESS_READ_WRITE_NV) && GetLastError() == ERROR_OPEN_FAILED);
	CHECK(!register_object(shared, texture, name, type, 7) && GetLastError() == ERROR_INVALID_DATA);
	CHECK((object = register_object(shared, texture, name, type, WGL_ACCESS_READ_WRITE_NV)));
	/* What the program bound and how it unpacks stay as they were. */
	glPixelStorei(GL_UNPACK_ROW_LENGTH, 3);
	glEnable(GL_SCISSOR_TEST);
	glScissor(0, 0, 1, 1);
	twice[0] = twice[1] = object;
	CHECK(!lock_objects(shared, 2, twice) && GetLastError() == ERROR_BUSY);
	CHECK(!unlock_objects(shared, 1, &object) && GetLastError() == ERROR_NOT_LOCKED);
	CHECK(lock_objects(shared, 1, &object));
	CHECK(!lock_objects(shared, 1, &object) && GetLastError() == ERROR_BUSY);
	CHECK(!object_access(object, WGL_ACCESS_READ_ONLY_NV) && GetLastError() == ERROR_BUSY);
	CHECK(!unregister_object(shared, object) && GetLastError() == ERROR_BUSY);
	{
		GLint row = 0, bound = -1;
		glGetIntegerv(GL_UNPACK_ROW_LENGTH, &row);
		glGetIntegerv(GL_FRAMEBUFFER_BINDING, &bound);
		CHECK(row == 3 && bound == 0 && glIsEnabled(GL_SCISSOR_TEST));
	}
	glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
	bind_frame(GL_FRAMEBUFFER, frame);
	if (type == GL_RENDERBUFFER)
		frame_render(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, type, name);
	else
		frame_texture(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, type, name, 0);
	CHECK(gl_pixel(5, 0) == 0xff00ff00);
	CHECK(gl_pixel(39, 29) == 0xff0000ff);
	/* OpenGL paints the two first rows red. */
	glScissor(0, 0, 40, 2);
	glClearColor(1, 0, 0, 1);
	glClear(GL_COLOR_BUFFER_BIT);
	CHECK(direct_pixel(texture, 5, 1) == 0xff0000ff);
	CHECK(unlock_objects(shared, 1, &object));
	CHECK(direct_pixel(texture, 5, 1) == 0xffff0000);
	CHECK(direct_pixel(texture, 39, 2) == 0xff0000ff);
	/* What is only read leaves the texture of Direct3D alone. */
	CHECK(object_access(object, WGL_ACCESS_READ_ONLY_NV) && lock_objects(shared, 1, &object));
	glClearColor(1, 1, 1, 1);
	glClear(GL_COLOR_BUFFER_BIT);
	CHECK(unlock_objects(shared, 1, &object) && direct_pixel(texture, 5, 1) == 0xffff0000);
	glDisable(GL_SCISSOR_TEST);
	bind_frame(GL_FRAMEBUFFER, 0);
	CHECK(!close_device(shared) && GetLastError() == ERROR_BUSY);
	CHECK(unregister_object(shared, object));
	ID3D11Texture2D_Release(texture);
	return 0;
}
