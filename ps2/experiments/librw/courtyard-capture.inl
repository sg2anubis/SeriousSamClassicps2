// Included in room_render.cpp so the capture uses the port's texture decoder.
namespace {
FILE* courtyardCapture;
std::vector<const RoomTexture*> capturedMaterials;
std::vector<const DrawSurface*> capturedSurfaces;
bool capturedCourtyard;
bool capturedRamp;
}

void BeginCourtyardCapture(float viewX, float viewY)
{
  if (capturedCourtyard) return;
  courtyardCapture = fopen("host:courtyard-capture.bin", "wb");
  if (!courtyardCapture) return;
  capturedRamp = false;
  const float view[] = {viewX, viewY};
  fwrite("SSC1", 1, 4, courtyardCapture);
  fwrite(view, sizeof(view), 1, courtyardCapture);
}

void EndCourtyardCapture()
{
  if (!courtyardCapture) return;
  fwrite("DONE", 1, 4, courtyardCapture);
  const bool complete = !ferror(courtyardCapture);
  capturedCourtyard = fclose(courtyardCapture) == 0 && complete && capturedRamp;
  courtyardCapture = nullptr;
  if (capturedCourtyard) {
    TraceRoom("COURTYARD CAPTURE DONE: %u surfaces, %u textures",
              static_cast<unsigned>(capturedSurfaces.size()),
              static_cast<unsigned>(capturedMaterials.size()));
  }
  capturedSurfaces.clear();
  capturedMaterials.clear();
}

void CaptureCourtyardSurface(const CameraTransform& camera, const DrawSurface& surface,
                             RoomDepth layer, bool ramp)
{
  if (!courtyardCapture || surface.mesh.empty()
      || std::find(capturedSurfaces.begin(), capturedSurfaces.end(), &surface) != capturedSurfaces.end()) return;
  capturedSurfaces.push_back(&surface);
  capturedRamp |= ramp;
  auto& mat = *surface.material;
  auto found = std::find(capturedMaterials.begin(), capturedMaterials.end(), &mat);
  const unsigned material = found - capturedMaterials.begin();
  if (found == capturedMaterials.end()) {
    if (!mat.pixels) DecodeTexture(mat, surface.alphaTest);
    capturedMaterials.push_back(&mat);
    const auto& tex = mat.texture;
    const unsigned header[] = {static_cast<unsigned>(tex.Width), static_cast<unsigned>(tex.Height),
                               static_cast<unsigned>(surface.alphaTest)};
    fwrite("TEX0", 1, 4, courtyardCapture);
    fwrite(header, sizeof(header), 1, courtyardCapture);
    const auto* indices = reinterpret_cast<const u8*>(tex.Mem);
    const auto* palette = reinterpret_cast<const u32*>(tex.Clut);
    const auto* packed = reinterpret_cast<const u16*>(tex.Mem);
    for (unsigned i = 0; i < header[0] * header[1]; ++i) {
      unsigned rgb;
      if (tex.PSM == GS_PSM_T8) rgb = palette[indices[i]] | 0xff000000u;
      else if (tex.PSM == GS_PSM_CT32) {
        const unsigned a = std::min(255u, (tex.Mem[i] >> 24) * 2u);
        rgb = (tex.Mem[i] & 0x00ffffffu) | (a << 24);
      } else {
        const auto p = packed[i];
        rgb = 0xff000000u | ((p & 31u) << 3) | ((p & 992u) << 6) | ((p & 31744u) << 9);
      }
      fwrite(&rgb, sizeof(rgb), 1, courtyardCapture);
    }
  }

  const auto& mesh = ramp ? surface.centeredMesh : surface.mesh;
  const unsigned header[] = {material, static_cast<unsigned>(mesh.size()),
                             static_cast<unsigned>(layer == RoomDepth::Background),
                             static_cast<unsigned>(ramp)};
  fwrite("MESH", 1, 4, courtyardCapture);
  fwrite(header, sizeof(header), 1, courtyardCapture);
  for (const auto& vertex : mesh) {
    const auto point = camera.ToCamera(vertex.point - camera.eye);
    const float data[] = {point(1), point(2), point(3),
                          vertex.s / mat.mexWidth, vertex.t / mat.mexHeight};
    fwrite(data, sizeof(data), 1, courtyardCapture);
  }
}
