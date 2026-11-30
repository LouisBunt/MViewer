#ifndef VIDEO_H
#define VIDEO_H

#include <vector>
#include "GL/glew.h"
#ifdef _WIN32
#include "GL/wglew.h"
#endif
// GLEW 2.x no longer pulls in GLU automatically (older vendored GLEW did), so include it
// explicitly for gluPerspective/gluLookAt etc. Present in the Windows SDK (32-bit) and vcpkg (x64).
#include <GL/glu.h>

#ifdef _WIN32
#    ifdef BUILDING_WOW_DLL
#        define _VIDEO_API_ __declspec(dllexport)
#    else
#        define _VIDEO_API_ __declspec(dllimport)
#    endif
#else
#    define _VIDEO_API_
#endif

struct VideoCaps
{
  int  colour;
  int alpha;
  int zBuffer;
  int accum;
  int stencil;
  int aaSamples;  // how many AA samples can this mode do?
  int hwAcc;  // Hardware Acceleration mode?
  GLboolean sampleBuffer;  // do we have an AA sample buffer?
  GLboolean doubleBuffer;  // double buffered?
};

class _VIDEO_API_ VideoSettings {

public:
  VideoSettings();
  ~VideoSettings();

  // Functions
  bool Init();
  void InitGL();
  void EnumDisplayModes();

  bool GetCompatibleWinMode(VideoCaps caps);
  bool GetAvailableMode();
  void ResizeGLScene(int width, int height);
  void SetMode();
  void SetCurrent();
  void SwapBuffers();
  void Release();
  
#ifdef _WINDOWS
  HWND GetHandle() {return hWnd;}
  void SetHandle(HWND hwnd, int bpp);

  // Resources
  HDC hDC;
  HWND hWnd;
  HGLRC hRC;
#else
  // Outside Windows the context belongs to the host program, which creates it with whatever
  // the platform offers and says here how SetCurrent() and SwapBuffers() reach it.
  void (*makeCurrentHook)();
  void (*swapBuffersHook)();
#endif

  bool init; 
  bool render;
  bool refresh;

  // OpenGL Settings
  int xRes, yRes;
  int pixelFormat;
  float fov;
  int desktopBPP;

  // Card capabilities
  std::vector<VideoCaps> capsList;
  VideoCaps curCap;
  int capIndex;

  int AnisofilterLevel;
  int numTextureUnits;

  // Card Info
  char *vendor;
  char *version;
  char *renderer;
  
  // Is there hardware support?
  bool hasHardware;
  bool secondPass;

  // Video card support for OGL Extensions
  bool supportFragProg;
  bool supportVertexProg;
  bool supportGLSL;
  bool supportCompression;// = false;
  bool supportMultiTex;//  = false;
  bool supportDrawRangeElements;//  = false;
  bool supportPointSprites;//  = false;
  bool supportShaders;//  = false;
  bool supportAntiAlias;//  = false;
  bool supportVBO;//  = false;
  bool supportPBO;//  = false;
  bool supportFBO;//  = false;
  bool supportNPOT;//  = false;
  bool supportOGL20;//  = false;
  bool supportWGLPixelFormat; 
  bool supportTexRects;

  bool useMasking;
  bool useEnvMapping;//  = true;
};

_VIDEO_API_ extern VideoSettings video;

#endif

