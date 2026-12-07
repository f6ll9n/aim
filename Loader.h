#pragma once
#include <Windows.h>
#include <memory>
#include <string>

class YoloDetector;
class ScreenCapture;

// ============================================================================
//  Loader — экран запуска софта в стилистике OCULUS 3D Gothic ASCII Eye.
//  Софт (захват, инференс, оверлей, меню) не запускается до инициализации
//  через это окно.
// ============================================================================
struct LoaderOptions
{
    bool useGpu           = true;
    bool openMenuOnLaunch = true;
    std::wstring onnxPath = L"best.onnx";
};

class Loader
{
public:
    static bool Run(HINSTANCE hInst,
                    const std::wstring& initialOnnxPath,
                    YoloDetector& det,
                    std::unique_ptr<ScreenCapture>& cap,
                    LoaderOptions& outOpts);
};
