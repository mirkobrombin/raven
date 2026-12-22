/* GDI's curved figures and polygons drawn into a memory context and read back, the same recorded in a path, and flood fills. The exit
   code names the first check that failed. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

enum { SIDE = 100 };
static const COLORREF white = RGB(255, 255, 255), black = RGB(0, 0, 0), red = RGB(255, 0, 0);

static void clear(HDC dc)
{
	PatBlt(dc, 0, 0, SIDE, SIDE, WHITENESS);
}

int raven_entry(void)
{
	static BITMAPINFO info;
	void *bits = NULL;
	info.bmiHeader.biSize = sizeof(info.bmiHeader);
	info.bmiHeader.biWidth = SIDE;
	info.bmiHeader.biHeight = -SIDE;
	info.bmiHeader.biPlanes = 1;
	info.bmiHeader.biBitCount = 32;
	const HDC dc = CreateCompatibleDC(NULL);
	const HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, NULL, 0);
	const HBRUSH brush = CreateSolidBrush(red);
	if (!dc || !bitmap || !brush || !SelectObject(dc, bitmap) || !SelectObject(dc, brush))
		return 1;

	/* The upper half of a circle, counterclockwise from its right end to its left end, then the lower half clockwise. */
	clear(dc);
	if (GetArcDirection(dc) != AD_COUNTERCLOCKWISE || !Arc(dc, 10, 10, 91, 91, 90, 50, 10, 50))
		return 2;
	if (GetPixel(dc, 50, 10) != black || GetPixel(dc, 50, 90) != white || GetPixel(dc, 50, 50) != white)
		return 3;
	if (SetArcDirection(dc, AD_CLOCKWISE) != AD_COUNTERCLOCKWISE || SetArcDirection(dc, 3) || !Arc(dc, 10, 10, 91, 91, 90, 50, 10, 50) ||
		GetPixel(dc, 50, 90) != black)
		return 4;
	SetArcDirection(dc, AD_COUNTERCLOCKWISE);

	/* A chord fills up to the line between its ends, a pie up to the centre. */
	clear(dc);
	if (!Chord(dc, 10, 10, 91, 91, 90, 50, 50, 10) || GetPixel(dc, 75, 30) != red || GetPixel(dc, 55, 45) != white)
		return 5;
	clear(dc);
	if (!Pie(dc, 10, 10, 91, 91, 90, 50, 50, 10) || GetPixel(dc, 55, 45) != red || GetPixel(dc, 45, 55) != white)
		return 6;

	/* ArcTo, AngleArc and PolyBezierTo draw from the current position and leave it at their end. */
	POINT at;
	clear(dc);
	MoveToEx(dc, 95, 50, NULL);
	if (!ArcTo(dc, 10, 10, 91, 91, 90, 50, 10, 50) || GetPixel(dc, 93, 50) != black || !GetCurrentPositionEx(dc, &at) || at.x != 10 || at.y != 50)
		return 7;
	clear(dc);
	MoveToEx(dc, 50, 50, NULL);
	if (!AngleArc(dc, 50, 50, 40, 0.0f, 90.0f) || GetPixel(dc, 70, 50) != black || !GetCurrentPositionEx(dc, &at) || at.x != 50 || at.y != 10)
		return 8;
	static const POINT curve[4] = {{10, 90}, {10, 10}, {90, 10}, {90, 90}};
	clear(dc);
	if (!PolyBezier(dc, curve, 4) || GetPixel(dc, 50, 30) != black || PolyBezier(dc, curve, 3))
		return 9;
	MoveToEx(dc, 10, 90, NULL);
	if (!PolyBezierTo(dc, curve + 1, 3) || !GetCurrentPositionEx(dc, &at) || at.x != 90 || at.y != 90)
		return 10;

	/* Two squares, one in the other: alternate filling leaves the inner one empty, winding fills it. */
	static const POINT squares[8] = {{10, 10}, {90, 10}, {90, 90}, {10, 90}, {30, 30}, {70, 30}, {70, 70}, {30, 70}};
	static const INT counts[2] = {4, 4};
	clear(dc);
	if (!PolyPolygon(dc, squares, counts, 2) || GetPixel(dc, 20, 50) != red || GetPixel(dc, 50, 50) != white || GetPixel(dc, 30, 50) != black)
		return 11;
	const HRGN alternate = CreatePolyPolygonRgn(squares, counts, 2, ALTERNATE), winding = CreatePolyPolygonRgn(squares, counts, 2, WINDING);
	if (!alternate || !winding || PtInRegion(alternate, 50, 50) || !PtInRegion(alternate, 20, 50) || !PtInRegion(winding, 50, 50))
		return 12;

	/* A fill up to the outline, one over a color, even with a brush of the color, and one that starts on the border. */
	if (!FloodFill(dc, 50, 50, black) || GetPixel(dc, 50, 50) != red || GetPixel(dc, 5, 5) != white || FloodFill(dc, 30, 50, black))
		return 13;
	if (!ExtFloodFill(dc, 5, 5, white, FLOODFILLSURFACE) || GetPixel(dc, 95, 95) != red || !ExtFloodFill(dc, 5, 5, red, FLOODFILLSURFACE) ||
		ExtFloodFill(dc, 5, 5, white, FLOODFILLSURFACE))
		return 14;

	/* In a path nothing is drawn; the path gives its points back, and an open figure is stroked without the line that closes it. */
	POINT points[8];
	BYTE types[8];
	clear(dc);
	if (!BeginPath(dc) || !MoveToEx(dc, 20, 20, NULL) || !LineTo(dc, 80, 20) || !LineTo(dc, 80, 80) || !Rectangle(dc, 30, 30, 41, 41) ||
		GetPath(dc, NULL, NULL, 0) != -1 || !EndPath(dc) || GetPixel(dc, 50, 20) != white)
		return 15;
	if (!FlattenPath(dc) || GetPath(dc, NULL, NULL, 0) != 7 || GetPath(dc, points, types, 8) != 7 || types[0] != PT_MOVETO ||
		types[2] != PT_LINETO || types[3] != PT_MOVETO || types[6] != (PT_LINETO | PT_CLOSEFIGURE) || points[1].x != 80 || points[6].y != 40)
		return 16;
	if (!StrokePath(dc) || GetPixel(dc, 50, 20) != black || GetPixel(dc, 50, 50) != white || GetPixel(dc, 40, 35) != black)
		return 17;
	return 0;
}
