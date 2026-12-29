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

    static bool IsPreUIEnabled();
    static constexpr const char* MENU_NAME = "MediaFrameworkMenu";
    
    // Public for Renderer.cpp access
    // Copies the instance's media into its engine texture; does nothing unless it renders at PreUI
    void UpdateEngineTexture(MediaInstance& instance, ID3D11Device* device, ID3D11DeviceContext* ctx);
    
private:
    bool EnsureEngineTexture(MediaInstance& instance, ID3D11Device* device);
    void CreateMovieAndShaderTarget();
    
    std::unique_ptr<MediaFrameworkShaderFXTarget> m_shaderTarget;
};
