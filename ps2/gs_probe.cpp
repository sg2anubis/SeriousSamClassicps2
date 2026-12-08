#include <tamtypes.h>
#include <dmaKit.h>
#include <gsKit.h>
#include <gsInline.h>

#include <debug.h>
#include <sifrpc.h>
#include <sio.h>
#include <unistd.h>

namespace {

constexpr int TextureSide = 64;
constexpr int FrameCount = 180;
constexpr int FarDepth = 0x2000;
constexpr int NearDepth = 0x8000;
constexpr u64 ClearColor = GS_SETREG_RGBAQ(26, 30, 40, 0x80, 0);

alignas(128) u32 farPixels[TextureSide * TextureSide];
alignas(128) u32 nearPixels[TextureSide * TextureSide];

bool UploadTexture(GSGLOBAL* gs, GSTEXTURE& texture, u32* pixels,
                   u32 light, u32 dark)
{
  for (int y = 0; y < TextureSide; ++y) {
    for (int x = 0; x < TextureSide; ++x) {
      const bool checker = ((x / 8) + (y / 8)) % 2 != 0;
      // An asymmetric border helps reveal a flipped or transposed texture.
      const bool border = y < 4 || x < 2;
      pixels[y * TextureSide + x] = border ? 0x80ffffff : (checker ? light : dark);
    }
  }

  texture.Width = TextureSide;
  texture.Height = TextureSide;
  texture.PSM = GS_PSM_CT32;
  texture.Filter = GS_FILTER_NEAREST;
  texture.Mem = pixels;
  const u32 size = gsKit_texture_size(texture.Width, texture.Height, texture.PSM);
  texture.Vram = gsKit_vram_alloc(gs, size, GSKIT_ALLOC_USERBUFFER);
  if (texture.Vram == GSKIT_ALLOC_ERROR) {
    return false;
  }
  gsKit_texture_upload(gs, &texture);
  return true;
}

GSPRIMSTQPOINT Vertex(GSGLOBAL* gs, float x, float y, int depth,
                      float u, float v, float reciprocalW)
{
  GSPRIMSTQPOINT point{};
  point.xyz2 = vertex_to_XYZ2(gs, x, y, depth);
  point.rgbaq = color_to_RGBAQ(0x80, 0x80, 0x80, 0x80, reciprocalW);
  point.stq = vertex_to_STQ(u * reciprocalW, v * reciprocalW);
  return point;
}

void DrawOverlap(GSGLOBAL* gs, GSTEXTURE& texture, float center, int depth)
{
  const bool near = depth == NearDepth;
  const float x = center + (near ? 27.0f : -27.0f);
  const float y = gs->Height * (near ? 0.41f : 0.46f);
  const GSPRIMSTQPOINT vertices[] = {
    Vertex(gs, x - 94.0f, y + 72.0f, depth, 0.0f, 1.0f, 1.0f),
    Vertex(gs, x + 94.0f, y + 72.0f, depth, 1.0f, 1.0f, 1.0f),
    Vertex(gs, x, y - 80.0f, depth, 0.5f, 0.0f, 1.0f),
  };
  gsKit_prim_list_triangle_goraud_texture_stq_3d(gs, &texture, 3, vertices);
}

void DrawRecedingQuad(GSGLOBAL* gs, GSTEXTURE& texture)
{
  const float center = gs->Width * 0.5f;
  const float top = gs->Height * 0.71f;
  const float bottom = gs->Height * 0.94f;
  constexpr float HalfWidth = 188.0f;
  constexpr float FarQ = 0.35f;
  const auto farLeft = Vertex(gs, center - HalfWidth * FarQ, top, FarDepth, 0.0f, 0.0f, FarQ);
  const auto farRight = Vertex(gs, center + HalfWidth * FarQ, top, FarDepth, 1.0f, 0.0f, FarQ);
  const auto nearLeft = Vertex(gs, center - HalfWidth, bottom, NearDepth, 0.0f, 1.0f, 1.0f);
  const auto nearRight = Vertex(gs, center + HalfWidth, bottom, NearDepth, 1.0f, 1.0f, 1.0f);
  const GSPRIMSTQPOINT vertices[] = {farLeft, farRight, nearRight, farLeft, nearRight, nearLeft};
  gsKit_prim_list_triangle_goraud_texture_stq_3d(gs, &texture, 6, vertices);
}

int Fail(const char* message)
{
  init_scr();
  scr_printf("%s\n", message);
  sio_puts(message);
  sleep(3);
  return 1;
}

} // namespace

int main()
{
  sceSifInitRpc(0);
  sio_init(115200, 0, 0, 0, 0);
  GSGLOBAL* const gs = gsKit_init_global();
  if (!gs) {
    return Fail("SSPS2 GS: could not allocate GS state");
  }

  gs->PSM = GS_PSM_CT16;
  gs->PSMZ = GS_PSMZ_16;
  gs->ZBuffering = GS_SETTING_ON;
  gs->PrimAlphaEnable = GS_SETTING_OFF;
  dmaKit_init(D_CTRL_RELE_OFF, D_CTRL_MFD_OFF, D_CTRL_STS_UNSPEC,
              D_CTRL_STD_OFF, D_CTRL_RCYC_8, 1 << DMA_CHANNEL_GIF);
  dmaKit_chan_init(DMA_CHANNEL_GIF);
  gsKit_init_screen(gs);
  gsKit_mode_switch(gs, GS_ONESHOT);
  gsKit_set_test(gs, GS_ATEST_OFF);
  gsKit_set_test(gs, GS_ZTEST_ON);

  GSTEXTURE farTexture{};
  GSTEXTURE nearTexture{};
  if (!UploadTexture(gs, farTexture, farPixels, 0x80e8ad54, 0x80975015)
      || !UploadTexture(gs, nearTexture, nearPixels, 0x805b92fc, 0x801b389e)) {
    gsKit_deinit_global(gs);
    return Fail("SSPS2 GS: textures did not fit in VRAM");
  }

  sio_puts("SSPS2 GS: textures uploaded");
  for (int frame = 0; frame < FrameCount; ++frame) {
    gsKit_clear(gs, ClearColor);
    const float left = gs->Width * 0.25f;
    const float right = gs->Width * 0.75f;
    DrawOverlap(gs, farTexture, left, FarDepth);
    DrawOverlap(gs, nearTexture, left, NearDepth);
    DrawOverlap(gs, nearTexture, right, NearDepth);
    DrawOverlap(gs, farTexture, right, FarDepth);
    DrawRecedingQuad(gs, farTexture);
    gsKit_queue_exec(gs);
    gsKit_sync_flip(gs);
  }
  gsKit_finish();
  gsKit_deinit_global(gs);

  const char* complete = "SSPS2 GS: submitted 180 frames";
  init_scr();
  scr_printf("%s\n", complete);
  sio_puts(complete);
  sleep(3);
  return 0;
}
