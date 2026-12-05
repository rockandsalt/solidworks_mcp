// dllmain.cpp : Implementation of DllMain.

#include "pch.h"
#include "framework.h"
#include "Resource.h"
#include "sldmcp_i.h"
#include "dllmain.h"

CsldmcpModule _AtlModule; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables): ATL's module object

// DLL Entry Point
extern "C" BOOL WINAPI DllMain(HINSTANCE hInstance, DWORD dwReason, LPVOID lpReserved)
{
	(void)hInstance;
	return _AtlModule.DllMain(dwReason, lpReserved);
}
