#include <GameMP/StdAfx.h>
#define DECL_DLL
#include <Entities/PlayerWeapons.h>
#undef DECL_DLL

#include <Engine/Graphics/Gfx_wrapper.h>
#include <Engine/Graphics/Font.h>
#include <Engine/Graphics/Raster.h>
#include <Engine/Math/Projection.h>

#include "runtime_hud.h"

#include <dmaKit.h>
#include <gsInline.h>
#include <gsTexManager.h>
#include <cmath>

extern void DrawHUD(const CPlayer* player, CDrawPort* drawPort, BOOL snooping);

namespace {

struct HudDrawContext {
  GSGLOBAL* graphics;
  std::vector<std::unique_ptr<RoomTexture>>& materials;
  unsigned triangles = 0;
};

HudDrawContext* activeHud = nullptr;

void DrawHudTriangles(INDEX count, const INDEX_T* indices, const GFXVertex* vertices,
                      const GFXTexCoord* coordinates, const GFXColor* colors)
{
  CTextureData* textureData = gfxPS2QuadTexture;
  GSTEXTURE* texture = nullptr;
  GSGLOBAL* const gs = activeHud->graphics;
  if (textureData) {
    auto* material = FindOrDecodeTexture(textureData->GetName(), activeHud->materials, true);
    if (!material) return;
    texture = &material->texture;
    BindRoomTexture(gs, *material);
  }

  for (INDEX i = 0; i + 2 < count; i += 3) {
    EnsureRoomQueueSpace(gs, 3 * sizeof(GSPRIMSTQPOINT));
    if (texture) {
      GSPRIMSTQPOINT triangles[3];
      for (unsigned j = 0; j < 3; ++j) {
        const INDEX index = indices[i + j];
        const auto& vertex = vertices[index];
        const auto& uv = coordinates[index].st;
        const auto& color = colors[index].ub;
        triangles[j].xyz2 = vertex_to_XYZ2(gs, vertex.x, vertex.y, 65535);
        triangles[j].stq = vertex_to_STQ(uv.s, uv.t);
        triangles[j].rgbaq = color_to_RGBAQ((color.r + 1) / 2, (color.g + 1) / 2,
                                          (color.b + 1) / 2, (color.a + 1) / 2, 1.0f);
      }
      gsKit_prim_list_triangle_goraud_texture_stq_3d(gs, texture, 3, triangles);
    } else {
      GSPRIMPOINT triangles[3];
      for (unsigned j = 0; j < 3; ++j) {
        const INDEX index = indices[i + j];
        const auto& vertex = vertices[index];
        const auto& color = colors[index].ub;
        triangles[j].xyz2 = vertex_to_XYZ2(gs, vertex.x, vertex.y, 65535);
        triangles[j].rgbaq = color_to_RGBAQ(color.r, color.g, color.b, (color.a + 1) / 2, 1.0f);
      }
      gsKit_prim_list_triangle_gouraud_3d(gs, 3, triangles);
    }
    ++activeHud->triangles;
  }
}

class HudDrawScope {
public:
  explicit HudDrawScope(HudDrawContext& context)
  {
    activeHud = &context;
    gfxPS2DrawTriangles = DrawHudTriangles;
    gfxPS2QuadTexture = nullptr;
    gsKit_set_test(context.graphics, GS_ZTEST_OFF);
    gsKit_set_clamp(context.graphics, GS_CMODE_CLAMP);
    gsKit_set_primalpha(context.graphics, GS_SETREG_ALPHA(0, 1, 0, 1, 0), GS_SETTING_OFF);
    context.graphics->PrimAlphaEnable = GS_SETTING_ON;
  }

  ~HudDrawScope()
  {
    auto* gs = activeHud->graphics;
    gs->PrimAlphaEnable = GS_SETTING_OFF;
    gsKit_set_clamp(gs, GS_CMODE_REPEAT);
    gsKit_set_test(gs, GS_ZTEST_ON);
    gfxPS2DrawTriangles = nullptr;
    gfxPS2QuadTexture = nullptr;
    activeHud = nullptr;
  }
};

void DrawCenterMessage(CDrawPort& drawPort, const CPlayer& player, const GSGLOBAL& gs)
{
  if (_pTimer->CurrentTick() >= player.m_tmCenterMessageEnd || player.m_strCenterMessage == "") return;
  drawPort.SetFont(_pfdDisplayFont);
  drawPort.SetTextScaling(static_cast<float>(gs.Width) / 640.0f);
  drawPort.SetTextAspect(1.0f);
  drawPort.PutTextCXY(player.m_strCenterMessage, gs.Width * 0.5f, gs.Height * 0.85f, C_WHITE | 0xdd);
}

} // namespace

RuntimeHud::~RuntimeHud() { Reset(); }

void RuntimeHud::Reset()
{
  if (!materials.empty()) dmaKit_wait_fast();
  for (const auto& material : materials) {
    gsKit_TexManager_free(graphics, &material->texture);
  }
  materials.clear();
}

void RuntimeHud::PrepareFonts()
{
  // Allocate before room staging fragments the heap. Reducing a font atlas
  // can erase single-pixel strokes on both the FPS overlay and HUD.
  for (const char* path : {"fonts/Console1.tex", "fonts/Numbers3.tex"}) {
    auto* font = FindOrDecodeTexture(CTFileName(CTString(path)), materials, true);
    font->keepFont = true;
    TraceRoom("SSPS2 HUD FONT: %s %ux%u", path, unsigned(font->texture.Width), unsigned(font->texture.Height));
  }
}

void RuntimeHud::TrimTextures()
{
  // The GS keeps its resident copies. Keep staging space bounded as weapon
  // and pickup icons appear and disappear during play.
  ReleaseUploadedRoomTextures(materials, 256 * 1024);
}

unsigned RuntimeHud::Draw(const RuntimeHudView& view)
{
  CPlayer& player = view.player;
  if (!view.cinematic && !player.m_penWeapons) return 0;
  CRaster raster(graphics->Width, graphics->Height, 0);
  HudDrawContext context{graphics, materials};
  HudDrawScope scope(context);
  auto& drawPort = raster.ra_MainDrawPort;
  if (view.cinematic) {
    const int barHeight = (graphics->Height - graphics->Width * 9 / 16) / 2;
    if (view.widescreen && barHeight >= 5) {
      EnsureRoomQueueSpace(graphics, 128);
      const u64 black = GS_SETREG_RGBAQ(0, 0, 0, 0x80, 0);
      gsKit_prim_sprite(graphics, 0, 0, graphics->Width, barHeight, 65535, black);
      gsKit_prim_sprite(graphics, 0, graphics->Height - barHeight,
                        graphics->Width, graphics->Height, 65535, black);
    }
    if (view.fade & CT_AMASK) {
      UBYTE red, green, blue, alpha;
      ColorToRGBA(view.fade, red, green, blue, alpha);
      EnsureRoomQueueSpace(graphics, 64);
      gsKit_prim_sprite(graphics, 0, 0, graphics->Width, graphics->Height, 65535,
                        GS_SETREG_RGBAQ(red, green, blue, (alpha + 1) / 2, 0));
    }
    DrawCenterMessage(drawPort, player, *graphics);
    return context.triangles;
  }
  if (player.GetFlags() & ENF_ALIVE) {
    CPerspectiveProjection3D projection;
    const float width = graphics->Width;
    const float height = graphics->Height;
    projection.FOVL() = std::atan(width * 0.5f / view.focal) * (360.0f / 3.14159265f);
    projection.ScreenBBoxL() = FLOATaabbox2D(FLOAT2D(0, 0), FLOAT2D(width, height));
    projection.FrontClipDistanceL() = 0.12f;
    projection.AspectRatioL() = 1.0f;
    auto placement = view.placement;
    static_cast<CPlayerWeapons&>(*player.m_penWeapons).RenderCrosshair(projection, &drawPort, placement);
  }
  DrawHUD(&player, &drawPort, FALSE);
  DrawCenterMessage(drawPort, player, *graphics);
  if (view.fps || view.diagnostic) {
    CTString timing, video;
    timing.PrintF("%u FPS  %u MS MAX  %u MS BUSY", view.fps, view.worstFrameMs, view.busyMs);
    video.PrintF("%uX%u %s  %s%s", static_cast<unsigned>(graphics->Width),
                 static_cast<unsigned>(graphics->Height),
                 graphics->Mode == GS_MODE_DTV_480P ? "480P" : graphics->Mode == GS_MODE_PAL ? "576I" : "480I",
                 view.diagnostic ? view.diagnostic : "", view.vu1Projection ? "  VU1" : "");
    drawPort.SetFont(_pfdConsoleFont);
    drawPort.SetTextScaling(1.0f);
    drawPort.SetTextAspect(1.0f);
    const int left = graphics->Width < 640 ? 24 : 48;
    const int top = graphics->Height < 400 ? 20 : 34;
    drawPort.PutText(timing, left, top, C_WHITE | 0xff);
    drawPort.PutText(video, left, top + 12, C_WHITE | 0xff);
    if (view.effects) drawPort.PutText(view.effects, left, top + 24, C_WHITE | 0xff);
  }
  return context.triangles;
}
