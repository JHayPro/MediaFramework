// MediaFrameworkMenu.cpp (MediaFramework)
#include "MediaFrameworkMenu.h"
#include "Globals.h"
#include "VideoQuad.h"

std::atomic<uint64_t> g_preUIMenuRefCount{ 0 };

namespace
{
    constexpr QuadRect kUIScreen{ 0.0f, 0.0f, 1920.0f, 1080.0f };
    constexpr const char* kMenuObjPath = "_root.MediaFrameworkMenuInstance";
}

// ============================================================================
// MediaFrameworkShaderFXTarget Implementation
// ============================================================================

void MediaFrameworkShaderFXTarget::AppendShaderFXInfos(
    RE::BSTArray<RE::UIShaderFXInfo>& a_colorFXInfos,
    RE::BSTArray<RE::UIShaderFXInfo>& a_backgroundFXInfos)
{
    {
    std::scoped_lock lock(g_videoMutex);

    // Add video quads for all active PreUI instances
    for (auto& [instanceId, instance] : g_mediaInstances) {
        if (instance.renderStage != RenderPipelineStage::PreUI) {
            continue;
        }

        if (!instance.isActive.load() || !instance.engineTexture.textureReady) {
            continue;
        }

		//NOTE: Might be placing the Menu over the button bar
        a_backgroundFXInfos.push_back(CreateShaderFXQuad(instance, kUIScreen));
    }
    }

    // Must run without g_videoMutex: the base function is detoured by HookedAppendShaderFXInfos, which locks it again
    RE::BSGFxShaderFXTarget::AppendShaderFXInfos(a_colorFXInfos, a_backgroundFXInfos);
}

// ============================================================================
// MediaFrameworkMenu Implementation
// ============================================================================

MediaFrameworkMenu::MediaFrameworkMenu()
{
    using Flags = RE::UI_MENU_FLAGS;
    
    menuFlags = static_cast<Flags>(0);
    menuFlags |= Flags::kAlwaysOpen;
    menuFlags |= Flags::kRequiresUpdate;
    menuFlags |= Flags::kCustomRendering;
    
    inputContext = RE::UserEvents::INPUT_CONTEXT_ID::kNone;
	depthPriority = RE::UI_DEPTH_PRIORITY::kBook;

    logger::info("MediaFrameworkMenu constructed (ShaderFX, depth=kScope)");
}

MediaFrameworkMenu::~MediaFrameworkMenu()
{
    // Remove shader target from array before destruction
    if (m_shaderTarget) {
        auto it = std::find(shaderFXObjects.begin(), shaderFXObjects.end(), m_shaderTarget.get());
        if (it != shaderFXObjects.end()) {
            shaderFXObjects.erase(it);
        }
    }
}

RE::UI_MESSAGE_RESULTS MediaFrameworkMenu::ProcessMessage(RE::UIMessage& a_message)
{
    // The refcount belongs to MF_OpenRenderMenu / MF_CloseRenderMenu; don't count show/hide messages too
    return RE::GameMenuBase::ProcessMessage(a_message);
}

void MediaFrameworkMenu::CreateMovieAndShaderTarget()
{
    // Load SWF movie
    Scaleform::GFx::Movie::ScaleModeType scaleMode = Scaleform::GFx::Movie::ScaleModeType::kShowAll;
    float bgAlpha = 0.0f;  // Transparent

    bool loaded = RE::BSScaleformManager::GetSingleton()->LoadMovie(
        *this, this->uiMovie, MENU_NAME, kMenuObjPath, scaleMode, bgAlpha);

    if (!loaded || !this->uiMovie) {
        logger::error("Failed to load movie: {}", MENU_NAME);
        return;
    }

    logger::info("Loaded SWF: {} with root: {}", MENU_NAME, kMenuObjPath);

    // Create shader target from movie
    m_shaderTarget = std::make_unique<MediaFrameworkShaderFXTarget>(*this->uiMovie, kMenuObjPath);
    this->shaderFXObjects.push_back(m_shaderTarget.get());
    
    logger::info("Created MediaFrameworkShaderFXTarget for movie");
}

bool MediaFrameworkMenu::EnsureEngineTexture(MediaInstance& instance, ID3D11Device* device)
{
    auto& texture = instance.engineTexture;

    if (texture.textureReady &&
        texture.width == instance.mediaWidth &&
        texture.height == instance.mediaHeight) {
        return true;
    }

    if (!instance.mediaTexture) {
        logger::error("Source texture not available for instance {}", instance.id);
        return false;
    }

    if (!this->uiMovie) {
        CreateMovieAndShaderTarget();
        if (!this->uiMovie) {
            logger::error("Failed to create movie for instance {}", instance.id);
            return false;
        }
    }

    texture.textureName = "MediaFrameworkVideo";
    texture.holderPath  = kMenuObjPath;

    if (!texture.Ensure(device, instance.mediaWidth, instance.mediaHeight)) {
        return false;
    }

    if (!texture.BindAndNotify(this->uiMovie.get())) {
        logger::error("Failed to bind texture to scaleform for instance {}", instance.id);
        return false;
    }

    return true;
}

void MediaFrameworkMenu::UpdateEngineTexture(MediaInstance& instance, ID3D11Device* device, ID3D11DeviceContext* ctx)
{
    if (instance.renderStage == RenderPipelineStage::PreUI && EnsureEngineTexture(instance, device)) {
        instance.engineTexture.Update(ctx, instance.mediaTexture.Get());
    }
}

bool MediaFrameworkMenu::IsPreUIEnabled()
{
    return g_preUIMenuRefCount.load(std::memory_order_acquire) > 0;
}
