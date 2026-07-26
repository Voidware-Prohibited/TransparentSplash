// MIT

#pragma once

#include "Modules/ModuleManager.h"

class TRANSPARENTSPLASH_API FTransparentSplash : public IModuleInterface
{
public:
	virtual void StartupModule() override;
	virtual void ShutdownModule() override;
	static FString GetProjectSplashPathWithFallback();

private:
	void HandleSplashShown();
	void ApplyTransparency(void* WindowHandle, const TArray<uint8>& DecodedPixels, int32 Width, int32 Height);
};
