#include "TransparentSplash.h"
#include "Misc/Paths.h"
#include "Misc/FileHelper.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "Modules/ModuleManager.h"
#include "Async/Async.h"
#include "Templates/Atomic.h"
#include "IImageWrapper.h"
#include "IImageWrapperModule.h"

#if PLATFORM_WINDOWS
#include "Windows/AllowWindowsPlatformTypes.h"
#include <windows.h>
#include <commctrl.h>
#include "Windows/HideWindowsPlatformTypes.h"

#pragma comment(lib, "comctl32.lib")

namespace TransparentSplashInternal
{
	static TAtomic<bool> GShuttingDown{ false };
	static constexpr UINT_PTR GSplashSubclassId = 0x5453504C; // 'TSPL'

	static LRESULT CALLBACK TransparentSplashSubclassProc(
		HWND Hwnd,
		UINT Msg,
		WPARAM WParam,
		LPARAM LParam,
		UINT_PTR uIdSubclass,
		DWORD_PTR dwRefData)
	{
		switch (Msg)
		{
		case WM_ERASEBKGND:
			return 1;

		case WM_PAINT:
		{
			PAINTSTRUCT Ps;
			BeginPaint(Hwnd, &Ps);
			EndPaint(Hwnd, &Ps);
			return 0;
		}

		case WM_NCDESTROY:
			RemoveWindowSubclass(Hwnd, &TransparentSplashSubclassProc, uIdSubclass);
			break;

		default:
			break;
		}

		return DefSubclassProc(Hwnd, Msg, WParam, LParam);
	}

	static HWND FindCurrentProcessSplashWindow()
	{
		const DWORD CurrentPid = GetCurrentProcessId();
		HWND FoundHwnd = nullptr;

		HWND Candidate = FindWindowExW(nullptr, nullptr, L"SplashScreenClass", nullptr);
		while (Candidate != nullptr)
		{
			DWORD WindowPid = 0;
			GetWindowThreadProcessId(Candidate, &WindowPid);
			if (WindowPid == CurrentPid)
			{
				FoundHwnd = Candidate;
				break;
			}
			Candidate = FindWindowExW(nullptr, Candidate, L"SplashScreenClass", nullptr);
		}

		return FoundHwnd;
	}
}

#elif PLATFORM_LINUX
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/Xatom.h>
#include <X11/extensions/shape.h>
#include <unistd.h>
#include <cstdint>

namespace TransparentSplashInternal
{
	static TAtomic<bool> GShuttingDown{ false };

	static Window FindWindowByPidRecursive(Display* XDisplay, Window CurrentWin, Atom NetWmPidAtom, unsigned long TargetPid)
	{
		Atom ActualType = None;
		int ActualFormat = 0;
		unsigned long NumItems = 0;
		unsigned long BytesAfter = 0;
		unsigned char* PropData = nullptr;

		if (XGetWindowProperty(
				XDisplay,
				CurrentWin,
				NetWmPidAtom,
				0,
				1,
				False,
				XA_CARDINAL,
				&ActualType,
				&ActualFormat,
				&NumItems,
				&BytesAfter,
				&PropData) == Success && PropData != nullptr)
		{
			const unsigned long WinPid = *reinterpret_cast<unsigned long*>(PropData);
			XFree(PropData);

			if (WinPid == TargetPid)
			{
				XWindowAttributes Attrs;
				if (XGetWindowAttributes(XDisplay, CurrentWin, &Attrs) && Attrs.map_state == IsViewable)
				{
					return CurrentWin;
				}
			}
		}

		Window RootReturn = None;
		Window ParentReturn = None;
		Window* Children = nullptr;
		unsigned int NumChildren = 0;
		Window Found = None;

		if (XQueryTree(XDisplay, CurrentWin, &RootReturn, &ParentReturn, &Children, &NumChildren))
		{
			for (unsigned int i = 0; i < NumChildren; ++i)
			{
				Found = FindWindowByPidRecursive(XDisplay, Children[i], NetWmPidAtom, TargetPid);
				if (Found != None)
				{
					break;
				}
			}
			if (Children)
			{
				XFree(Children);
			}
		}

		return Found;
	}

	static Window FindCurrentProcessSplashWindowX11(Display* XDisplay)
	{
		if (!XDisplay)
		{
			return None;
		}

		const Atom NetWmPidAtom = XInternAtom(XDisplay, "_NET_WM_PID", True);
		if (NetWmPidAtom == None)
		{
			return None;
		}

		const unsigned long CurrentPid = static_cast<unsigned long>(getpid());
		const int ScreenCount = ScreenCount(XDisplay);

		for (int ScreenIdx = 0; ScreenIdx < ScreenCount; ++ScreenIdx)
		{
			Window Root = RootWindow(XDisplay, ScreenIdx);
			Window Found = FindWindowByPidRecursive(XDisplay, Root, NetWmPidAtom, CurrentPid);
			if (Found != None)
			{
				return Found;
			}
		}

		return None;
	}
}
#endif

IMPLEMENT_MODULE(FTransparentSplash, TransparentSplash)

void FTransparentSplash::StartupModule()
{
#if PLATFORM_WINDOWS || PLATFORM_LINUX
	TransparentSplashInternal::GShuttingDown.Store(false);
#endif
	HandleSplashShown();
}

void FTransparentSplash::ShutdownModule()
{
#if PLATFORM_WINDOWS || PLATFORM_LINUX
	TransparentSplashInternal::GShuttingDown.Store(true);
#endif
}

FString FTransparentSplash::GetProjectSplashPathWithFallback()
{
	const FString ProjectSplashDir = FPaths::Combine(FPaths::ProjectContentDir(), TEXT("Splash"));

	const FString ProjectSplashPng = FPaths::Combine(ProjectSplashDir, TEXT("Splash.png"));
	if (IFileManager::Get().FileExists(*ProjectSplashPng))
	{
		return FPaths::ConvertRelativePathToFull(ProjectSplashPng);
	}

	const FString ProjectSplashBmp = FPaths::Combine(ProjectSplashDir, TEXT("Splash.bmp"));
	if (IFileManager::Get().FileExists(*ProjectSplashBmp))
	{
		return FPaths::ConvertRelativePathToFull(ProjectSplashBmp);
	}

	const FString EngineSplash = FPaths::Combine(FPaths::EngineContentDir(), TEXT("Splash"), TEXT("Splash.bmp"));
	return FPaths::ConvertRelativePathToFull(EngineSplash);
}

void FTransparentSplash::HandleSplashShown()
{
	const FString ImagePath = GetProjectSplashPathWithFallback();

	TArray<uint8> FileData;
	if (!FFileHelper::LoadFileToArray(FileData, *ImagePath) || FileData.Num() == 0)
	{
		return;
	}

	IImageWrapperModule& ImageWrapperModule = FModuleManager::LoadModuleChecked<IImageWrapperModule>(FName("ImageWrapper"));
	const EImageFormat Format = ImageWrapperModule.DetectImageFormat(FileData.GetData(), FileData.Num());
	TSharedPtr<IImageWrapper> ImageWrapper = ImageWrapperModule.CreateImageWrapper(Format);

	if (!ImageWrapper.IsValid() || !ImageWrapper->SetCompressed(FileData.GetData(), FileData.Num()))
	{
		return;
	}

	TArray<uint8> UncompressedRaw;
	if (!ImageWrapper->GetRaw(ERGBFormat::BGRA, 8, UncompressedRaw))
	{
		return;
	}

	const int32 Width = ImageWrapper->GetWidth();
	const int32 Height = ImageWrapper->GetHeight();

#if PLATFORM_WINDOWS
	if (HWND ExistingHwnd = TransparentSplashInternal::FindCurrentProcessSplashWindow())
	{
		ApplyTransparency(ExistingHwnd, UncompressedRaw, Width, Height);
		return;
	}

	AsyncTask(ENamedThreads::AnyBackgroundThreadNormalTask, [this, Pixels = MoveTemp(UncompressedRaw), Width, Height]()
	{
		constexpr int32 MaxAttempts = 200; // 2.0s timeout
		constexpr float PollIntervalSec = 0.01f;

		for (int32 Attempt = 0; Attempt < MaxAttempts; ++Attempt)
		{
			if (TransparentSplashInternal::GShuttingDown.Load())
			{
				return;
			}

			if (HWND FoundHwnd = TransparentSplashInternal::FindCurrentProcessSplashWindow())
			{
				FPlatformProcess::Sleep(0.001f);
				ApplyTransparency(FoundHwnd, Pixels, Width, Height);
				return;
			}

			FPlatformProcess::Sleep(PollIntervalSec);
		}
	});

#elif PLATFORM_LINUX
	AsyncTask(ENamedThreads::AnyBackgroundThreadNormalTask, [this, Pixels = MoveTemp(UncompressedRaw), Width, Height]()
	{
		constexpr int32 MaxAttempts = 200; // 2.0s timeout
		constexpr float PollIntervalSec = 0.01f;

		for (int32 Attempt = 0; Attempt < MaxAttempts; ++Attempt)
		{
			if (TransparentSplashInternal::GShuttingDown.Load())
			{
				return;
			}

			Display* XDisplay = XOpenDisplay(nullptr);
			if (XDisplay)
			{
				Window FoundWin = TransparentSplashInternal::FindCurrentProcessSplashWindowX11(XDisplay);
				XCloseDisplay(XDisplay);

				if (FoundWin != None)
				{
					FPlatformProcess::Sleep(0.005f);
					ApplyTransparency(reinterpret_cast<void*>(FoundWin), Pixels, Width, Height);
					return;
				}
			}

			FPlatformProcess::Sleep(PollIntervalSec);
		}
	});
#endif
}

void FTransparentSplash::ApplyTransparency(void* WindowHandle, const TArray<uint8>& DecodedPixels, int32 Width, int32 Height)
{
	if (DecodedPixels.Num() < Width * Height * 4 || Width <= 0 || Height <= 0)
	{
		return;
	}

#if PLATFORM_WINDOWS
	HWND Hwnd = WindowHandle
		? static_cast<HWND>(WindowHandle)
		: TransparentSplashInternal::FindCurrentProcessSplashWindow();

	if (!Hwnd || !IsWindow(Hwnd))
	{
		return;
	}

	SetWindowSubclass(
		Hwnd,
		&TransparentSplashInternal::TransparentSplashSubclassProc,
		TransparentSplashInternal::GSplashSubclassId,
		0
	);

	const LONG_PTR ExStyle = GetWindowLongPtrW(Hwnd, GWL_EXSTYLE);
	SetWindowLongPtrW(Hwnd, GWL_EXSTYLE, ExStyle | WS_EX_LAYERED);

	RECT WindowRect = {};
	GetWindowRect(Hwnd, &WindowRect);
	const int32 OldWidth = WindowRect.right - WindowRect.left;
	const int32 OldHeight = WindowRect.bottom - WindowRect.top;

	POINT DestPt = {
		WindowRect.left + (OldWidth - Width) / 2,
		WindowRect.top + (OldHeight - Height) / 2
	};
	POINT SrcPt = { 0, 0 };
	SIZE Size = { Width, Height };

	HDC ScreenDc = GetDC(nullptr);
	HDC MemDc = CreateCompatibleDC(ScreenDc);

	BITMAPINFOHEADER Bi = {};
	Bi.biSize = sizeof(BITMAPINFOHEADER);
	Bi.biWidth = Width;
	Bi.biHeight = -Height; // Top-down DIB
	Bi.biPlanes = 1;
	Bi.biBitCount = 32;
	Bi.biCompression = BI_RGB;

	void* Bits = nullptr;
	HBITMAP HBitmap = CreateDIBSection(ScreenDc, reinterpret_cast<BITMAPINFO*>(&Bi), DIB_RGB_COLORS, &Bits, nullptr, 0);

	if (HBitmap && Bits)
	{
		const uint8* SrcPixels = DecodedPixels.GetData();
		uint8* DstPixels = static_cast<uint8*>(Bits);
		const int32 PixelCount = Width * Height;

		for (int32 i = 0; i < PixelCount; ++i)
		{
			const int32 Offset = i * 4;
			const uint8 Alpha = SrcPixels[Offset + 3];

			DstPixels[Offset + 0] = static_cast<uint8>((SrcPixels[Offset + 0] * Alpha + 127) / 255); // B
			DstPixels[Offset + 1] = static_cast<uint8>((SrcPixels[Offset + 1] * Alpha + 127) / 255); // G
			DstPixels[Offset + 2] = static_cast<uint8>((SrcPixels[Offset + 2] * Alpha + 127) / 255); // R
			DstPixels[Offset + 3] = Alpha;                                                            // A
		}

		HBITMAP OldBmp = static_cast<HBITMAP>(SelectObject(MemDc, HBitmap));

		BLENDFUNCTION Blend = {};
		Blend.BlendOp = AC_SRC_OVER;
		Blend.BlendFlags = 0;
		Blend.SourceConstantAlpha = 255;
		Blend.AlphaFormat = AC_SRC_ALPHA;

		UpdateLayeredWindow(Hwnd, ScreenDc, &DestPt, &Size, MemDc, &SrcPt, 0, &Blend, ULW_ALPHA);

		SelectObject(MemDc, OldBmp);
		DeleteObject(HBitmap);
	}

	DeleteDC(MemDc);
	ReleaseDC(nullptr, ScreenDc);

#elif PLATFORM_LINUX
	Display* XDisplay = XOpenDisplay(nullptr);
	if (!XDisplay)
	{
		return;
	}

	Window XWin = WindowHandle
		? reinterpret_cast<Window>(WindowHandle)
		: TransparentSplashInternal::FindCurrentProcessSplashWindowX11(XDisplay);

	if (XWin == None)
	{
		XCloseDisplay(XDisplay);
		return;
	}

	int ShapeEventBase = 0;
	int ShapeErrorBase = 0;
	if (!XShapeQueryExtension(XDisplay, &ShapeEventBase, &ShapeErrorBase))
	{
		XCloseDisplay(XDisplay);
		return;
	}

	// Resize and re-center the splash window if PNG dimensions differ from the initial splash window
	XWindowAttributes Attrs;
	if (XGetWindowAttributes(XDisplay, XWin, &Attrs))
	{
		if (Attrs.width != Width || Attrs.height != Height)
		{
			const int NewX = Attrs.x + (Attrs.width - Width) / 2;
			const int NewY = Attrs.y + (Attrs.height - Height) / 2;
			XMoveResizeWindow(XDisplay, XWin, NewX, NewY, static_cast<unsigned int>(Width), static_cast<unsigned int>(Height));
		}

		// Paint the PNG's BGRA pixels onto the X11 window so PNG artwork replaces any fallback BMP
		if (Attrs.depth >= 24)
		{
			TArray<uint8> ImageBuffer = DecodedPixels;
			XImage* XImg = XCreateImage(
				XDisplay,
				Attrs.visual,
				static_cast<unsigned int>(Attrs.depth),
				ZPixmap,
				0,
				reinterpret_cast<char*>(ImageBuffer.GetData()),
				static_cast<unsigned int>(Width),
				static_cast<unsigned int>(Height),
				32,
				Width * 4
			);

			if (XImg)
			{
				GC Gc = XCreateGC(XDisplay, XWin, 0, nullptr);
				XPutImage(XDisplay, XWin, Gc, XImg, 0, 0, 0, 0, static_cast<unsigned int>(Width), static_cast<unsigned int>(Height));
				XFreeGC(XDisplay, Gc);

				// Detach data pointer before XDestroyImage so TArray owns memory cleanup
				XImg->data = nullptr;
				XDestroyImage(XImg);
			}
		}
	}

	// Build a 1-bit LSBFirst bitmap mask (1 = opaque, 0 = transparent) for XShapeCombineMask
	const int32 BytesPerRow = (Width + 7) / 8;
	TArray<uint8> MaskBits;
	MaskBits.SetNumZeroed(BytesPerRow * Height);

	const uint8* SrcPixels = DecodedPixels.GetData();
	constexpr uint8 AlphaThreshold = 128;

	for (int32 Y = 0; Y < Height; ++Y)
	{
		uint8* RowPtr = MaskBits.GetData() + (Y * BytesPerRow);
		const uint8* PixelRow = SrcPixels + (Y * Width * 4);

		for (int32 X = 0; X < Width; ++X)
		{
			const uint8 Alpha = PixelRow[X * 4 + 3];
			if (Alpha >= AlphaThreshold)
			{
				RowPtr[X >> 3] |= static_cast<uint8>(1u << (X & 7));
			}
		}
	}

	Pixmap ShapeMask = XCreateBitmapFromData(
		XDisplay,
		XWin,
		reinterpret_cast<const char*>(MaskBits.GetData()),
		static_cast<unsigned int>(Width),
		static_cast<unsigned int>(Height)
	);

	if (ShapeMask != None)
	{
		XShapeCombineMask(XDisplay, XWin, ShapeBounding, 0, 0, ShapeMask, ShapeSet);
		XFreePixmap(XDisplay, ShapeMask);
	}

	XFlush(XDisplay);
	XCloseDisplay(XDisplay);
#endif
}
