#include "TransparentSplash.h"
#include "Misc/Paths.h"
#include "IImageWrapper.h"
#include "IImageWrapperModule.h"

#if PLATFORM_WINDOWS
#include "Windows/AllowWindowsPlatformTypes.h"
#include <windows.h>
#include "Windows/HideWindowsPlatformTypes.h"
#elif PLATFORM_LINUX
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#endif

IMPLEMENT_MODULE(FTransparentSplash, TransparentSplash)

void FTransparentSplash::StartupModule()
{
    // Hook early delegate or execute initialization
    HandleSplashShown();
}

void FTransparentSplash::ShutdownModule()
{
}

FString FTransparentSplash::GetProjectSplashPathWithFallback()
{
    // Check for project custom splash (supports game Splash.bmp or editor EdSplash.bmp)
    FString ProjectSplash = FPaths::Combine(FPaths::ProjectContentDir(), TEXT("Splash"), TEXT("Splash.bmp"));
    
    if (IFileManager::Get().FileExists(*ProjectSplash))
    {
        return FPaths::ConvertRelativePathToFull(ProjectSplash);
    }

    // Fallback to the default Engine splash image
    FString EngineSplash = FPaths::Combine(FPaths::EngineContentDir(), TEXT("Splash"), TEXT("Splash.bmp"));
    return FPaths::ConvertRelativePathToFull(EngineSplash);
}

void FTransparentSplash::HandleSplashShown()
{
    // FString PluginDir = IPluginManager::Get().FindPlugin("TransparentSplash")->GetBaseDir();
    // FString ImagePath = FPaths::Combine(PluginDir, TEXT("Resources/EdSplash.png")); // Or .bmp

    FString ImagePath = GetProjectSplashPathWithFallback(); // Or .bmp
    
    TArray<uint8> FileData;
    if (!FFileHelper::LoadFileToArray(FileData, *ImagePath))
    {
        // ImagePath = FPaths::Combine(PluginDir, TEXT("Resources/EdSplash.bmp"));
        FFileHelper::LoadFileToArray(FileData, *ImagePath);
    }

    if (FileData.Num() == 0) return;

    IImageWrapperModule& ImageWrapperModule = FModuleManager::LoadModuleChecked<IImageWrapperModule>(FName("ImageWrapper"));
    EImageFormat Format = ImageWrapperModule.DetectImageFormat(FileData.GetData(), FileData.Num());
    TSharedPtr<IImageWrapper> ImageWrapper = ImageWrapperModule.CreateImageWrapper(Format);

    if (ImageWrapper.IsValid() && ImageWrapper->SetCompressed(FileData.GetData(), FileData.Num()))
    {
        TArray<uint8> UncompressedRaw;
        if (ImageWrapper->GetRaw(ERGBFormat::BGRA, 8, UncompressedRaw))
        {
            // Retrieve native window handle from Slate/Viewport platform framework
            void* HWNDVal = nullptr; // Fetch active platform window reference here
            ApplyTransparency(HWNDVal, UncompressedRaw, ImageWrapper->GetWidth(), ImageWrapper->GetHeight());
        }
    }
}

void FTransparentSplash::ApplyTransparency(void* WindowHandle, const TArray<uint8>& DecodedPixels, int32 Width, int32 Height)
{
    if (!WindowHandle) return;

#if PLATFORM_WINDOWS
    HWND Hwnd = (HWND)WindowHandle;
    SetWindowLong(Hwnd, GWL_EXSTYLE, GetWindowLong(Hwnd, GWL_EXSTYLE) | WS_EX_LAYERED);

    HDC ScreenDc = GetDC(NULL);
    HDC MemDc = CreateCompatibleDC(ScreenDc);

    BITMAPINFOHEADER Bi = { sizeof(BITMAPINFOHEADER), Width, -Height, 1, 32, BI_RGB, 0, 0, 0, 0, 0 };
    void* Bits = nullptr;
    HBITMAP HBitmap = CreateDIBSection(ScreenDc, (BITMAPINFO*)&Bi, DIB_RGB_COLORS, &Bits, NULL, 0);

    if (HBitmap && Bits)
    {
        FMemory::Memcpy(Bits, DecodedPixels.GetData(), DecodedPixels.Num());
        HBITMAP OldBmp = (HBITMAP)SelectObject(MemDc, HBitmap);

        POINT DestPt = { 0, 0 };
        SIZE Size = { Width, Height };
        BLENDFUNCTION Blend = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };

        UpdateLayeredWindow(Hwnd, ScreenDc, &DestPt, &Size, MemDc, &DestPt, 0, &Blend, ULW_ALPHA);

        SelectObject(MemDc, OldBmp);
        DeleteObject(HBitmap);
    }
    DeleteDC(MemDc);
    ReleaseDC(NULL, ScreenDc);

#elif PLATFORM_LINUX
    // Linux X11 composite alpha update implementation
    Display* XDisplay = XOpenDisplay(nullptr);
    if (XDisplay)
    {
        Window XWin = (Window)(FCString::Atoi((TCHAR*)WindowHandle));
        // Setup XRender or Shape extension masks using DecodedPixels alpha data
        XFlush(XDisplay);
        XCloseDisplay(XDisplay);
    }
#endif
}
