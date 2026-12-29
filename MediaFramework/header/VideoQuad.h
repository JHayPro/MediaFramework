// VideoQuad.h (MediaFramework)
// Placement and drawing of a media instance's quad, shared by every render path.
#pragma once
#include "PCH.h"
#include "Globals.h"

struct QuadRect
{
    float left;
    float top;
    float right;
    float bottom;
};

inline constexpr QuadRect kNdcScreen{ -1.0f, 1.0f, 1.0f, -1.0f };

/** @brief The part of `screen` the instance covers: its window, or all of it when fullscreen. */
QuadRect GetTargetRect(const MediaInstance& instance, const QuadRect& screen);

/** @brief ShaderFX background quad for the instance, in the UI coordinates of `screen`. */
RE::UIShaderFXInfo CreateShaderFXQuad(const MediaInstance& instance, const QuadRect& screen);

/** @brief Write the two triangles (6 vertices, UV 0-1) covering an NDC rect. */
void WriteQuadVertices(Vertex* verts, const QuadRect& rect);

/**
 * @brief Draw the instance's media with the video shader.
 * The caller saves state and owns the render target, viewport and blend/raster/depth state.
 */
void DrawVideoQuad(ID3D11DeviceContext* ctx, const MediaInstance& instance, ID3D11Buffer* vertexBuffer, float targetAspect);
