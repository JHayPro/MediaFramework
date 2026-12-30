// MediaFrameworkMenu.h (MediaFramework)
#pragma once
#include "PCH.h"
#include "Globals.h"

/**
 * @brief Custom ShaderFX target that renders video quads
 * This replaces the need for manual quad population
 */
class MediaFrameworkShaderFXTarget : public RE::BSGFxShaderFXTarget
{
public:
    using RE::BSGFxShaderFXTarget::BSGFxShaderFXTarget;
    
    // Override to add video quads
    void AppendShaderFXInfos(
        RE::BSTArray<RE::UIShaderFXInfo>& a_colorFXInfos,
        RE::BSTArray<RE::UIShaderFXInfo>& a_backgroundFXInfos) override;
};

/**
 * @brief Menu that manages video rendering via ShaderFX
 */
class MediaFrameworkMenu : public RE::GameMenuBase
{
public:
    MediaFrameworkMenu();
    ~MediaFrameworkMenu() override;

    RE::UI_MESSAGE_RESULTS ProcessMessage(RE::UIMessage& a_message) override;

    // UI thread: notifies the SWF of textures the render thread created
    void AdvanceMovie(float a_timeDelta, std::uint64_t a_time) override;

    static bool IsPreUIEnabled();
    static constexpr const char* MENU_NAME = "MediaFrameworkMenu";
    
    // Render thread, caller holds g_videoMutex. Copies the instance's media into its engine texture;
    // does nothing unless it renders at PreUI
    static void UpdateEngineTexture(MediaInstance& instance, ID3D11Device* device, ID3D11DeviceContext* ctx);
    
private:
    void CreateMovieAndShaderTarget();
    
    std::unique_ptr<MediaFrameworkShaderFXTarget> m_shaderTarget;
};
