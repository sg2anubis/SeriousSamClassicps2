/* Copyright (c) 2002-2012 Croteam Ltd. 
This program is free software; you can redistribute it and/or modify
it under the terms of version 2 of the GNU General Public License as published by
the Free Software Foundation


This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License along
with this program; if not, write to the Free Software Foundation, Inc.,
51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA. */

#include <Engine/StdH.h>
#include <Engine/Brushes/Brush.h>
#include <Engine/Brushes/BrushTransformed.h>
#include <Engine/Brushes/BrushArchive.h>
#include <Engine/Base/Stream.h>
#include <Engine/Light/LightSource.h>
#include <Engine/Light/Gradient.h>
#include <Engine/Entities/ShadingInfo.h>
#include <Engine/Base/ListIterator.inl>
#include <Engine/Graphics/Color.h>
#include <Engine/Templates/StaticArray.cpp>
#include <Engine/World/World.h>
#include <Engine/Entities/Entity.h>

#include <Engine/Light/Shadows_internal.h>
#ifdef PLATFORM_DREAMCAST
#include <Engine/Base/FixedObjectPages.h>
#include <Engine/Network/Compression.h>
#include <malloc.h>
#include <new>
#endif

#if defined(PLATFORM_DREAMCAST) && defined(DC_HW_SOUND)
#include <Engine/Sound/Dreamcast/DCAicaSound.h>
#include <dc/sound/sound.h>
#include <dc/spu.h>
#include <kos/dbgio.h>
extern "C" int dc_bOptShadowMaskSpu;
#endif

#define VERSION_CURRENT 1

// max allowed size of shadowmap in pixels
#define MAX_SHADOWMAP_SIZE 65536

#ifdef PLATFORM_DREAMCAST
namespace {

static_assert(sizeof(CBrushShadowLayer) == 40, "Dreamcast shadow layer layout");

CFixedObjectPages<CBrushShadowLayer> shadowLayerPages;

} // namespace

void *CBrushShadowLayer::operator new(size_t size)
{
  ASSERT(size == sizeof(CBrushShadowLayer));
  (void)size;
  return shadowLayerPages.Allocate();
}

void CBrushShadowLayer::operator delete(void *pointer) noexcept
{
  shadowLayerPages.Free(pointer);
}
#endif

CBrushShadowLayer::CBrushShadowLayer()
{
  bsl_ulFlags = 0;
  bsl_pbsmShadowMap = NULL;
  bsl_plsLightSource = NULL;
#ifndef PLATFORM_DREAMCAST
  SetRectangle({0, 0, 0, 0});
#endif
#ifdef PLATFORM_DREAMCAST
  bsl_ulMaskBits = 0;
#endif
  SetMaskBits(0);
  bsl_colLastAnim = C_BLACK;
}

// destructor
CBrushShadowLayer::~CBrushShadowLayer(void)
{
  DiscardShadows();
#ifdef PLATFORM_DREAMCAST
  delete GetWideLayer();
#endif
}

void CBrushShadowLayer::SetRectangle(const Rectangle &rectangle)
{
#ifdef PLATFORM_DREAMCAST
  static_assert(sizeof(uintptr_t) == 4, "Packed shadow rectangles need 32-bit pointers");
  static_assert(alignof(WideLayer) >= 2, "Wide shadow layers need an aligned pointer");
  const uintptr_t minU = rectangle.minU;
  const uintptr_t minV = rectangle.minV;
  const uintptr_t sizeU = rectangle.sizeU;
  const uintptr_t sizeV = rectangle.sizeV;
  WideLayer *wide = GetWideLayer();
  if (minU <= 255 && minV <= 255 && sizeU <= 255 && sizeV <= 127 &&
      bsl_ulMaskBits != WideMaskBits && (!wide || !wide->extraFlags)) {
    delete wide;
    bsl_ulRectangle = (minU << 1) | (minV << 9) | (sizeU << 17) | (sizeV << 25);
  } else {
    MakeWideLayer().rectangle = rectangle;
  }
#else
  bsl_pixMinU = rectangle.minU;
  bsl_pixMinV = rectangle.minV;
  bsl_pixSizeU = rectangle.sizeU;
  bsl_pixSizeV = rectangle.sizeV;
#endif
}


#ifdef PLATFORM_DREAMCAST
CBrushShadowLayer::WideLayer &CBrushShadowLayer::MakeWideLayer()
{
  if (auto *wide = GetWideLayer()) return *wide;
  auto *wide = new WideLayer{GetRectangle(), 0, 0};
  bsl_ulRectangle = reinterpret_cast<uintptr_t>(wide) | 1;
  return *wide;
}
#endif

void CBrushShadowLayer::SetFlags(ULONG flags)
{
#ifdef PLATFORM_DREAMCAST
  if (flags & ~KnownFlags) MakeWideLayer().extraFlags = flags & ~KnownFlags;
  else if (auto *wide = GetWideLayer()) wide->extraFlags = 0;
  bsl_ulFlags = flags & KnownFlags;
#else
  bsl_ulFlags = flags;
#endif
}

ULONG CBrushShadowLayer::GetFlags() const
{
#ifdef PLATFORM_DREAMCAST
  if (const auto *wide = GetWideLayer()) return bsl_ulFlags | wide->extraFlags;
#endif
  return bsl_ulFlags;
}

void CBrushShadowLayer::SetMaskBits(SLONG bits)
{
#ifdef PLATFORM_DREAMCAST
  if (ULONG(bits) >= WideMaskBits) {
    MakeWideLayer().maskBits = bits;
    bsl_ulMaskBits = WideMaskBits;
  } else {
    bsl_ulMaskBits = bits;
  }
#else
  bsl_slSizeInPixels = bits;
#endif
}

SLONG CBrushShadowLayer::GetMaskBits() const
{
#ifdef PLATFORM_DREAMCAST
  return bsl_ulMaskBits == WideMaskBits ? GetWideLayer()->maskBits : SLONG(bsl_ulMaskBits);
#else
  return bsl_slSizeInPixels;
#endif
}

#ifdef PLATFORM_DREAMCAST
namespace {
struct PackedShadowMask {
  SLONG size;

  UBYTE *Bytes() { return reinterpret_cast<UBYTE *>(this + 1); }
};

#ifdef DC_HW_SOUND
// Four-aligned pointers have tags 0 and 2. Inline main-RAM masks use tag 1.
constexpr uintptr_t ShadowMaskSpuTag = 3;
constexpr unsigned ShadowMaskSpuAddressBits = 21;
constexpr uintptr_t ShadowMaskSpuAddressMask = ((uintptr_t(1) << ShadowMaskSpuAddressBits) - 1) & ~ShadowMaskSpuTag;
constexpr SLONG ShadowMaskSpuPackedLimit = (1L << (32 - ShadowMaskSpuAddressBits)) - 1;
constexpr size_t ShadowMaskSpuBytes = 512 * 1024;
constexpr size_t ShadowMaskSoundReserve = 1024 * 1024;
CTCriticalSection shadowMaskSpuLock;
uintptr_t shadowMaskSpuBase = 0;
size_t shadowMaskSpuUsed = 0;
size_t shadowMaskSpuCount = 0;

uintptr_t StoreShadowMaskInSpu(UBYTE *bytes, size_t size)
{
  CTSingleLock lock(&shadowMaskSpuLock, TRUE);
  const size_t padded = (size + 3) & ~size_t(3);
  if (padded > ShadowMaskSpuBytes - shadowMaskSpuUsed) return 0;
  if (!shadowMaskSpuBase) {
    if (DCAica_SpuFree() < long(ShadowMaskSpuBytes + ShadowMaskSoundReserve)) return 0;
    shadowMaskSpuBase = snd_mem_malloc(ShadowMaskSpuBytes);
    if (!shadowMaskSpuBase) return 0;
    dbgio_printf("SSDC: reserved 512 KiB of sound RAM for static shadow masks\n");
  }
  const uintptr_t offset = shadowMaskSpuBase + shadowMaskSpuUsed;
  memset(bytes + size, 0, padded - size);
  spu_memload(offset, bytes, padded);
  shadowMaskSpuUsed += padded;
  ++shadowMaskSpuCount;
  return offset | ShadowMaskSpuTag;
}

void FreeShadowMaskInSpu()
{
  CTSingleLock lock(&shadowMaskSpuLock, TRUE);
  ASSERT(shadowMaskSpuCount > 0);
  if (--shadowMaskSpuCount != 0) return;
  dbgio_printf("SSDC: released %lu bytes of static shadow masks in sound RAM\n",
               (unsigned long)shadowMaskSpuUsed);
  snd_mem_free(shadowMaskSpuBase);
  shadowMaskSpuBase = 0;
  shadowMaskSpuUsed = 0;
}
#endif
}

#ifdef DC_HW_SOUND
long DCShadowMaskPendingSoundReservation()
{
  CTSingleLock lock(&shadowMaskSpuLock, TRUE);
  return dc_bOptShadowMaskSpu && !shadowMaskSpuBase ? ShadowMaskSpuBytes : 0;
}
#endif
#endif

UBYTE *CBrushShadowLayer::GetMask(UBYTE *scratch)
{
#ifdef PLATFORM_DREAMCAST
#ifdef DC_HW_SOUND
  if ((bsl_mask & 3) == ShadowMaskSpuTag) {
    const uintptr_t address = bsl_mask & ShadowMaskSpuAddressMask;
    const SLONG packedSize = bsl_mask >> ShadowMaskSpuAddressBits;
    if (packedSize) {
      alignas(uint32_t) UBYTE packed[ShadowMaskSpuPackedLimit + 1];
      spu_memread(packed, address, packedSize);
      SLONG size = MaskScratchBytes;
      CRLEBBCompressor compressor;
      compressor.Unpack(packed, packedSize, scratch, size);
      ASSERT(size == (GetMaskBits() + 7) / 8);
    } else {
      spu_memread(scratch, address, (GetMaskBits() + 7) / 8);
    }
    return scratch;
  }
#endif
  if (bsl_mask & 1) return reinterpret_cast<UBYTE *>(&bsl_mask) + 1;
  if (bsl_mask & 2) {
    auto *packed = reinterpret_cast<PackedShadowMask *>(bsl_mask & ~uintptr_t(2));
    SLONG size = MaskScratchBytes;
    CRLEBBCompressor compressor;
    compressor.Unpack(packed->Bytes(), packed->size, scratch, size);
    return scratch;
  }
  return reinterpret_cast<UBYTE *>(bsl_mask);
#else
  return bsl_mask;
#endif
}

// Read legacy and current on-disc masks without changing their byte layout.
void CBrushShadowLayer::ReadMask_t(CTStream &stream, SLONG size)
{
  ASSERT(!HasMask());
#ifdef PLATFORM_DREAMCAST
  static_assert(sizeof(bsl_mask) == 4 && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__,
                "Inline shadow masks require a 32-bit little-endian target");
  if (size > 0 && size <= SLONG(sizeof(bsl_mask) - 1)) {
    bsl_mask = 1;
    stream.Read_t(reinterpret_cast<UBYTE *>(&bsl_mask) + 1, size);
    return;
  }
  // Keep masks that exceed the read and decode buffers in their original form.
  if (size >= 16 && size <= MaskScratchBytes) {
    alignas(uint32_t) UBYTE raw[MaskScratchBytes];
    alignas(uint32_t) UBYTE encoded[MaskScratchBytes * 129 / 128 + 5];
    stream.Read_t(raw, size);
    CRLEBBCompressor compressor;
    SLONG encodedSize = compressor.NeededDestinationSize(size);
    compressor.Pack(raw, size, encoded, encodedSize);
#ifdef DC_HW_SOUND
    if (dc_bOptShadowMaskSpu && GetMaskBits() > 0 && size == (GetMaskBits() + 7) / 8) {
      if (encodedSize <= ShadowMaskSpuPackedLimit && encodedSize < size) {
        bsl_mask = StoreShadowMaskInSpu(encoded, encodedSize);
        if (bsl_mask) {
          bsl_mask |= uintptr_t(encodedSize) << ShadowMaskSpuAddressBits;
          return;
        }
      } else {
        bsl_mask = StoreShadowMaskInSpu(raw, size);
        if (bsl_mask) return;
      }
    }
#endif
    // Require enough savings to release at least one heap alignment unit.
    if (encodedSize + SLONG(sizeof(PackedShadowMask)) + 8 <= size) {
      auto *packed = static_cast<PackedShadowMask *>(AllocMemory(sizeof(PackedShadowMask) + encodedSize));
      packed->size = encodedSize;
      memcpy(packed->Bytes(), encoded, encodedSize);
      ASSERT((reinterpret_cast<uintptr_t>(packed) & 3) == 0);
      bsl_mask = reinterpret_cast<uintptr_t>(packed) | 2;
    } else {
      auto *mask = static_cast<UBYTE *>(AllocMemory(size));
      memcpy(mask, raw, size);
      TakeMask(mask);
    }
    return;
  }
#endif
  auto *mask = static_cast<UBYTE *>(AllocMemory(size));
  TakeMask(mask);
  stream.Read_t(mask, size);
}

void CBrushShadowLayer::TakeMask(UBYTE *mask)
{
  ASSERT(!HasMask());
#ifdef PLATFORM_DREAMCAST
  ASSERT((reinterpret_cast<uintptr_t>(mask) & 3) == 0);
  bsl_mask = reinterpret_cast<uintptr_t>(mask);
#else
  bsl_mask = mask;
#endif
}

void CBrushShadowLayer::FreeMask()
{
#ifdef PLATFORM_DREAMCAST
#ifdef DC_HW_SOUND
  if ((bsl_mask & 3) == ShadowMaskSpuTag) FreeShadowMaskInSpu();
#endif
  if (bsl_mask && !(bsl_mask & 1)) FreeMemory(reinterpret_cast<void *>(bsl_mask & ~uintptr_t(2)));
  bsl_mask = 0;
#else
  if (bsl_mask) FreeMemory(bsl_mask);
  bsl_mask = nullptr;
#endif
}

// discard shadows but keep the layer
void CBrushShadowLayer::DiscardShadows(void)
{
  // if the layer is calculated
  if (HasMask()) {
    FreeMask();
    SetMaskBits(0);
  }
  bsl_ulFlags&=~(BSLF_CALCULATED|BSLF_ALLDARK|BSLF_ALLLIGHT);
}


/*
 * Discard shadow on the polygon.
 */
void CBrushPolygon::DiscardShadows(void)
{
  bpo_smShadowMap.DiscardAllLayers();
  InitializeShadowMap();
}


/* Initialize shadow map for the polygon. */
void CBrushPolygon::InitializeShadowMap(void)
{
  // reset shadow mapping to be default for its plane
  SetShadowMapping(CMappingDefinition());
  // init the bounding box of the shadow map as empty
  MEXaabbox2D boxPolygonMap;
  // for each edge in polygon
  FOREACHINSTATICARRAY(bpo_abpePolygonEdges, CBrushPolygonEdge, itbpe) {
    // find coordinates for first vertex
    FLOAT3D v0, v1;
    itbpe->GetVertexCoordinatesRelative(v0, v1);
    // find mapping coordinates for first vertex
    MEX2D vTexture;
    GetShadowMapping().GetTextureCoordinates(
      bpo_pbplPlane->GetRelativeMapping(), v0, vTexture);
    // add the vertex to the box
    boxPolygonMap |= vTexture;
  }

  // extract mexel dimensions from the bounding box
  MEX2D vmexShadowMin = boxPolygonMap.Min();
  MEX mexMinU = vmexShadowMin(1);
  MEX mexMinV = vmexShadowMin(2);
  MEX2D vmexShadowSize = boxPolygonMap.Size();
  MEX mexSizeU = vmexShadowSize(1);
  MEX mexSizeV = vmexShadowSize(2);

  // mip level is initially minimum mip level that generates needed precision for the polygon
  // (size=(2^ub)*0.5m) (-1 is for *0.5m)
  INDEX iMipLevel = (MAX_MEX_LOG2+bpo_bppProperties.bpp_sbShadowClusterSize-1);

  // expand shadow map for the sake of dark corners
  if( bpo_ulFlags&BPOF_DARKCORNERS) {
    mexSizeU += 2<<iMipLevel;
    mexSizeV += 2<<iMipLevel;
  }
  // round the dimensions up to power of 2
  INDEX iSizeULog2 = (INDEX)ceil(Log2(mexSizeU));
  INDEX iSizeVLog2 = (INDEX)ceil(Log2(mexSizeV));
  mexSizeU = 1<<iSizeULog2;
  mexSizeV = 1<<iSizeVLog2;

  // calculate dimensions in pixels and eventually reduce shadowmap size
  PIX pixSizeU  = mexSizeU>>iMipLevel;
  PIX pixSizeV  = mexSizeV>>iMipLevel;
  INDEX iMipAdj = ClampTextureSize( (PIX)MAX_SHADOWMAP_SIZE, _pGfx->gl_pixMaxTextureDimension, pixSizeU, pixSizeV);
  pixSizeU   = ClampDn( pixSizeU>>iMipAdj, (INDEX)1);
  pixSizeV   = ClampDn( pixSizeV>>iMipAdj, (INDEX)1);
  iMipLevel += iMipAdj;

  // move shadow map offset for the sake of dark corners
  if( bpo_ulFlags&BPOF_DARKCORNERS) {
    mexMinU -= 1<<iMipLevel;
    mexMinV -= 1<<iMipLevel;
  }
  // recalculate dimensions and offsets in mex back from the dimensions in pixels
  mexSizeU = (pixSizeU<<iMipLevel);
  mexSizeV = (pixSizeV<<iMipLevel);
  MEX mexOffsetU = -mexMinU;
  MEX mexOffsetV = -mexMinV;
  // remember size of polygon (not necessarily 2^n) (min is always (0,0))
  bpo_smShadowMap.sm_pixPolygonSizeU = Min( (PIX)((vmexShadowSize(1)>>iMipLevel)+3), pixSizeU);
  bpo_smShadowMap.sm_pixPolygonSizeV = Min( (PIX)((vmexShadowSize(2)>>iMipLevel)+3), pixSizeV);
  // safety check
  ASSERT( bpo_smShadowMap.sm_pixPolygonSizeU <= _pGfx->gl_pixMaxTextureDimension &&
          bpo_smShadowMap.sm_pixPolygonSizeV <= _pGfx->gl_pixMaxTextureDimension &&
         (bpo_smShadowMap.sm_pixPolygonSizeU*bpo_smShadowMap.sm_pixPolygonSizeV) <= MAX_SHADOWMAP_SIZE);

  // initialize the shadow map
  bpo_smShadowMap.Initialize(iMipLevel, mexOffsetU, mexOffsetV, mexSizeU, mexSizeV);
  // discard polygon mask if calculated
  if (bpo_smShadowMap.bsm_pubPolygonMask != NULL) {
    FreeMemory(bpo_smShadowMap.bsm_pubPolygonMask);
    bpo_smShadowMap.bsm_pubPolygonMask = NULL;
  }

  // discard all cached shading infos for models
  DiscardShadingInfos();
}

// get shadow/light percentage at given coordinates in shadow layer
FLOAT CBrushShadowLayer::GetLightStrength(PIX pixU, PIX pixV, FLOAT fLRRatio, FLOAT fUDRatio)
{
  // if full dark layer
  if (bsl_ulFlags&BSLF_ALLDARK) {
    // full dark
    return 0.0f;
  }
  if (!HasMask() || (bsl_ulFlags & BSLF_ALLLIGHT)) {
    return 1.0f;
  }
  alignas(uint32_t) UBYTE scratch[MaskScratchBytes];
  const UBYTE *mask = GetMask(scratch);
  const Rectangle rectangle = GetRectangle();
  if (pixU < rectangle.minU || pixV < rectangle.minV ||
      pixU >= rectangle.minU + rectangle.sizeU || pixV >= rectangle.minV + rectangle.sizeV) {
    return 1.0f;
  }

  // get the coordinates of the four pixels
  PIX pixU0 = pixU-rectangle.minU; PIX pixU1 = Min(pixU0+1, rectangle.sizeU-1);
  PIX pixV0 = pixV-rectangle.minV; PIX pixV1 = Min(pixV0+1, rectangle.sizeV-1);
  ULONG ulOffsetUL = pixU0+pixV0*rectangle.sizeU;
  ULONG ulOffsetUR = pixU1+pixV0*rectangle.sizeU;
  ULONG ulOffsetDL = pixU0+pixV1*rectangle.sizeU;
  ULONG ulOffsetDR = pixU1+pixV1*rectangle.sizeU;
  // get light at the four pixels
  FLOAT fUL=0.0f, fUR=0.0f, fDL=0.0f, fDR=0.0f;
  if (mask[ulOffsetUL/8]&(1<<(ulOffsetUL%8))) { fUL = 1.0f; };
  if (mask[ulOffsetUR/8]&(1<<(ulOffsetUR%8))) { fUR = 1.0f; };
  if (mask[ulOffsetDL/8]&(1<<(ulOffsetDL%8))) { fDL = 1.0f; };
  if (mask[ulOffsetDR/8]&(1<<(ulOffsetDR%8))) { fDR = 1.0f; };

  // return interpolated value
  return Lerp( Lerp(fUL, fUR, fLRRatio), Lerp(fDL, fDR, fLRRatio), fUDRatio);
}

static void ReadShadowLayerRectangle_t(CTStream &stream, CBrushShadowLayer &layer)
{
  CBrushShadowLayer::Rectangle rectangle;
  stream >> rectangle.minU >> rectangle.minV >> rectangle.sizeU >> rectangle.sizeV;
  layer.SetRectangle(rectangle);
}

void CBrushShadowMap::ReadLayers_t( CTStream *pstrm)  // throw char *
{
  BOOL bUncalculated = FALSE;
  // if the old version of layers information is really saved here
  if (pstrm->PeekID_t()==CChunkID("SHLY")) {  // shadow layers
    pstrm->ExpectID_t("SHLY");

    // read number of layers
    INDEX ctLayers;
    *pstrm>>ctLayers;
    // for each shadow layer
    for(INDEX iLayer=0; iLayer<ctLayers; iLayer++) {
      // create a new layer
      CBrushShadowLayer *pbsl = new CBrushShadowLayer;
      pbsl->bsl_colLastAnim = 0x12345678;
      // attach it to the shadow map
      bsm_lhLayers.AddTail(pbsl->bsl_lnInShadowMap);
      // make the layer point to its shadow map
      pbsl->bsl_pbsmShadowMap = this;
      // make the light pointer dummy (it is set while loading lights)
      pbsl->bsl_plsLightSource = NULL;

      // read the layer data
      ULONG flags;
      *pstrm >> flags;
      pbsl->SetFlags(flags);
      // if it is new version
      if (pbsl->bsl_ulFlags&BSLF_RECTANGLE) {
        SLONG slLayerSize;
        *pstrm>>slLayerSize;
        if (slLayerSize != 0) {
          pbsl->ReadMask_t(*pstrm, slLayerSize);
        } else {
          bUncalculated = TRUE;
        }
        // read layer rectangle
        ReadShadowLayerRectangle_t(*pstrm, *pbsl);
      // if it is old version
      } else {
        // skip it
        SLONG slLayerSize;
        *pstrm>>slLayerSize;
        if (slLayerSize != 0) {
          pstrm->Seek_t(slLayerSize, CTStream::SD_CUR);
        }
        bUncalculated = TRUE;
        // destroy it
        pbsl->bsl_lnInShadowMap.Remove();
        delete pbsl;
      }
    }
  // if the new version of layers information is really saved here
  } else if (pstrm->PeekID_t()==CChunkID("SHLA")) {  // shadow layers
    pstrm->ExpectID_t("SHLA");
    // read polygon size
    *pstrm>>sm_pixPolygonSizeU;
    *pstrm>>sm_pixPolygonSizeV;

    // read number of layers
    INDEX ctLayers;
    *pstrm>>ctLayers;
    // for each shadow layer
    for(INDEX iLayer=0; iLayer<ctLayers; iLayer++) {
      // create a new layer
      CBrushShadowLayer *pbsl = new CBrushShadowLayer;
      pbsl->bsl_colLastAnim = 0x12345678;
      // attach it to the shadow map
      bsm_lhLayers.AddTail(pbsl->bsl_lnInShadowMap);
      // make the layer point to its shadow map
      pbsl->bsl_pbsmShadowMap = this;
      // make the light pointer dummy (it is set while loading lights)
      pbsl->bsl_plsLightSource = NULL;

      // read the layer data
      ULONG flags;
      *pstrm >> flags;
      pbsl->SetFlags(flags);
      SLONG slLayerSize;
      *pstrm>>slLayerSize;
      if (slLayerSize != 0) {
        pstrm->Seek_t(slLayerSize, CTStream::SD_CUR);
      }
      bUncalculated = TRUE;
      pbsl->bsl_ulFlags&=~BSLF_CALCULATED;
      // read layer rectangle
      ReadShadowLayerRectangle_t(*pstrm, *pbsl);

    }
  // if the new version of layers information is really saved here
  } else if (pstrm->PeekID_t()==CChunkID("SHAL")) {  // shadow layers
    pstrm->ExpectID_t("SHAL");
    // read version number
    INDEX iVersion;
    *pstrm>>iVersion;
    ASSERT(iVersion==VERSION_CURRENT);
    // read polygon size
    *pstrm>>sm_pixPolygonSizeU;
    *pstrm>>sm_pixPolygonSizeV;

    // read number of layers
    INDEX ctLayers;
    *pstrm>>ctLayers;
    // for each shadow layer
    for(INDEX iLayer=0; iLayer<ctLayers; iLayer++) {
      // create a new layer
      CBrushShadowLayer *pbsl = new CBrushShadowLayer;
      pbsl->bsl_colLastAnim = 0x12345678;
      // attach it to the shadow map
      bsm_lhLayers.AddTail(pbsl->bsl_lnInShadowMap);
      // make the layer point to its shadow map
      pbsl->bsl_pbsmShadowMap = this;
      // make the light pointer dummy (it is set while loading lights)
      pbsl->bsl_plsLightSource = NULL;

      // read the layer data
      ULONG flags;
      *pstrm >> flags;
      pbsl->SetFlags(flags);
      SLONG bits;
      *pstrm >> bits;
      pbsl->SetMaskBits(bits);
      if (bits != 0) {
        SLONG slLayerSize = (bits+7)/8;
        pbsl->ReadMask_t(*pstrm, slLayerSize);
      } else {
        bUncalculated = TRUE;
      }
      // read layer rectangle
      ReadShadowLayerRectangle_t(*pstrm, *pbsl);

      // fixup for old levels before alllight and alldark flags
      if ((pbsl->bsl_ulFlags&BSLF_CALCULATED)
        && (!pbsl->HasMask())
        &&!(pbsl->bsl_ulFlags&BSLF_ALLLIGHT)
        &&!(pbsl->bsl_ulFlags&BSLF_ALLDARK)) {
        pbsl->bsl_ulFlags|=BSLF_ALLLIGHT;
      }
    }
  }

  // if some layers are uncalculated
  if (bUncalculated) {
    extern CWorld *_pwoCurrentLoading;  // world that is currently loading
#ifdef PS2_ROOM_VIEWER
    // The archive-only viewer keeps the serialized layers but has no world lighting queue.
    if (_pwoCurrentLoading == nullptr) return;
#endif
    // add the shadow map for calculation
    _pwoCurrentLoading->wo_baBrushes.ba_lhUncalculatedShadowMaps
      .AddTail(bsm_lnInUncalculatedShadowMaps);
  }
}

void CBrushShadowMap::WriteLayers_t( CTStream *pstrm) // throw char *
{
  pstrm->WriteID_t("SHAL"); // shadow layers
  // write version number
  *pstrm<<INDEX(VERSION_CURRENT);

  // write polygon size
  *pstrm<<sm_pixPolygonSizeU;
  *pstrm<<sm_pixPolygonSizeV;

  // write number of layers
  INDEX ctLayers = 0;
  {FOREACHINLIST(CBrushShadowLayer, bsl_lnInShadowMap, bsm_lhLayers, itbsl) {
    if (itbsl->bsl_plsLightSource->ls_ulFlags&LSF_NONPERSISTENT) {
      continue;
    }
    ctLayers++;
  }}
  *pstrm<<ctLayers;
  // for each shadow layer
  FOREACHINLIST(CBrushShadowLayer, bsl_lnInShadowMap, bsm_lhLayers, itbsl) {
    CBrushShadowLayer &bsl = *itbsl;
    if (itbsl->bsl_plsLightSource->ls_ulFlags&LSF_NONPERSISTENT) {
      continue;
    }
    // write the layer data
    *pstrm << bsl.GetFlags();
    if (!bsl.HasMask()) {
      *pstrm<<SLONG(0);
    } else {
      const SLONG bits = bsl.GetMaskBits();
      *pstrm << bits;
      SLONG slLayerSize = (bits+7)/8;
      alignas(uint32_t) UBYTE scratch[CBrushShadowLayer::MaskScratchBytes];
      pstrm->Write_t(bsl.GetMask(scratch), slLayerSize); // the bit packed layer mask
    }
    // write layer rectangle
    const CBrushShadowLayer::Rectangle rectangle = bsl.GetRectangle();
    *pstrm << rectangle.minU << rectangle.minV << rectangle.sizeU << rectangle.sizeV;
  }
}

// constructor
CBrushShadowMap::CBrushShadowMap(void)
{
  bsm_pubPolygonMask = NULL;  // no polygon mask is calculated initially
  sm_pixPolygonSizeU = -1;    // polygon size must be calculated
  sm_pixPolygonSizeV = -1;
}

// discard all layers on this shadow map
void CBrushShadowMap::DiscardAllLayers(void)
{
  // for each shadow layer
  FORDELETELIST(CBrushShadowLayer, bsl_lnInShadowMap, bsm_lhLayers, itbsl) {
    // delete it
    delete &*itbsl;
  }
  // uncache the shadow map
  Uncache();
}


// discard shadows on all layers on this shadow map
void CBrushShadowMap::DiscardShadows(void)
{
  // for each shadow layer
  FORDELETELIST(CBrushShadowLayer, bsl_lnInShadowMap, bsm_lhLayers, itbsl) {
    // discard shadows on it
    itbsl->DiscardShadows();
  }
}


// remove shadow layers without valid light source
void CBrushShadowMap::RemoveDummyLayers(void)
{
  // for each shadow layer
  FORDELETELIST(CBrushShadowLayer, bsl_lnInShadowMap, bsm_lhLayers, itbsl) {
    // if dummy
    if (itbsl->bsl_plsLightSource==NULL) {
      // remove it
      delete &*itbsl;
    }
  }
}

// destructor
CBrushShadowMap::~CBrushShadowMap(void)
{
  // discard all layers before deleting the object itself
  DiscardAllLayers();
  // discard polygon mask if calculated
  if (bsm_pubPolygonMask != NULL) {
    FreeMemory(bsm_pubPolygonMask);
    bsm_pubPolygonMask = NULL;
  }
}

#ifdef PS2_ROOM_VIEWER
void CBrushShadowMap::MixLayers(INDEX firstMip, INDEX lastMip, BOOL dynamic)
{
  CShadowMap::MixLayers(firstMip, lastMip, dynamic);
}
#endif

// queue the shadow map for calculation
void CBrushShadowMap::QueueForCalculation(void)
{
  // if not already queued
  if (!bsm_lnInUncalculatedShadowMaps.IsLinked()) {
    // find the world of the polygon
    CBrushPolygon *pbpo = GetBrushPolygon();
    CBrushSector *pbsc = pbpo->bpo_pbscSector;
    CBrushMip *pbm = pbsc->bsc_pbmBrushMip;
    CBrush3D *pbr = pbm->bm_pbrBrush;
    CWorld *pwo = pbr->br_penEntity->GetWorld();
    // queue the shadow map in the world
    pwo->wo_baBrushes.ba_lhUncalculatedShadowMaps.AddTail(bsm_lnInUncalculatedShadowMaps);
  }
}


// calculate the rectangle where a light influences the shadow map
void CBrushShadowMap::FindLightRectangle(CLightSource &ls, class CLightRectangle &lr)
{
  // get needed data
  CBrushPolygon &bpoPolygon = *GetBrushPolygon();
  const FLOATplane3D &plPlane = bpoPolygon.bpo_pbplPlane->bpl_plAbsolute;
  INDEX iMipLevel = sm_iFirstMipLevel;
  FLOAT3D vLight;
  PIX pixMinU, pixMinV, pixMaxU, pixMaxV;

  // if the light is directional
  if( ls.ls_ulFlags&LSF_DIRECTIONAL)
  {
    pixMinU = 0;
    pixMinV = 0;
    // rectangle is around entire shadowmap
    // pixMaxU = PIX(sm_mexWidth >>iMipLevel);
    // pixMaxV = PIX(sm_mexHeight>>iMipLevel);
    // rectangle is around entire polygon
    pixMaxU = Min( sm_pixPolygonSizeU+16, sm_mexWidth >>iMipLevel);
    pixMaxV = Min( sm_pixPolygonSizeV+16, sm_mexHeight>>iMipLevel);
  }
  // if the light is point
  else
  {
    // light position is at the light entity
    vLight = ls.ls_penEntity->GetPlacement().pl_PositionVector;
    // find the point where the light is closest to the polygon
    FLOAT3D vHotPoint = plPlane.ProjectPoint(vLight);
    lr.lr_fLightPlaneDistance = plPlane.PointDistance(vLight);

    CEntity *penWithPolygon = bpoPolygon.bpo_pbscSector->bsc_pbmBrushMip->bm_pbrBrush->br_penEntity;
    ASSERT(penWithPolygon!=NULL);
    const FLOATmatrix3D &mPolygonRotation = penWithPolygon->GetRotationMatrix();
    const FLOAT3D &vPolygonTranslation = penWithPolygon->GetPlacement().pl_PositionVector;

    vHotPoint = (vHotPoint-vPolygonTranslation)*!mPolygonRotation;

    Vector<MEX, 2> vmexHotPoint;
    bpoPolygon.GetShadowMapping().GetTextureCoordinates(
      bpoPolygon.bpo_pbplPlane->GetRelativeMapping(), vHotPoint, vmexHotPoint);

    if( !(bpoPolygon.bpo_ulFlags&BPOF_DARKCORNERS)) {
      lr.lr_fpixHotU = FLOAT(vmexHotPoint(1)+sm_mexOffsetX+(1<<iMipLevel))/(1L<<iMipLevel);
      lr.lr_fpixHotV = FLOAT(vmexHotPoint(2)+sm_mexOffsetY+(1<<iMipLevel))/(1L<<iMipLevel);
    } else {
      lr.lr_fpixHotU = FLOAT(vmexHotPoint(1)+sm_mexOffsetX)/(1L<<iMipLevel);
      lr.lr_fpixHotV = FLOAT(vmexHotPoint(2)+sm_mexOffsetY)/(1L<<iMipLevel);
    }
    // calculate maximum radius of light on the polygon
    MEX mexFallOff = MEX( sqrt(ls.ls_rFallOff*ls.ls_rFallOff -
                               lr.lr_fLightPlaneDistance*lr.lr_fLightPlaneDistance)*1024.0f);
    // find rectangle coordinates from that
    pixMinU = ((vmexHotPoint(1)+sm_mexOffsetX-mexFallOff)>>iMipLevel);
    pixMinV = ((vmexHotPoint(2)+sm_mexOffsetY-mexFallOff)>>iMipLevel);
    pixMaxU = ((vmexHotPoint(1)+sm_mexOffsetX+mexFallOff)>>iMipLevel)+1;
    pixMaxV = ((vmexHotPoint(2)+sm_mexOffsetY+mexFallOff)>>iMipLevel)+1;
    // clamp the rectangle to the size of shadow map
    // pixMinU = Min( Max(pixMinU, 0L), sm_mexWidth >>iMipLevel);
    // pixMinV = Min( Max(pixMinV, 0L), sm_mexHeight>>iMipLevel);
    // pixMaxU = Min( Max(pixMaxU, 0L), sm_mexWidth >>iMipLevel);
    // pixMaxV = Min( Max(pixMaxV, 0L), sm_mexHeight>>iMipLevel);
    // clamp the rectangle to the size of polygon
    pixMinU = Min( Max(pixMinU, (PIX)0), Min(sm_pixPolygonSizeU+16, sm_mexWidth >>iMipLevel));
    pixMinV = Min( Max(pixMinV, (PIX)0), Min(sm_pixPolygonSizeV+16, sm_mexHeight>>iMipLevel));
    pixMaxU = Min( Max(pixMaxU, (PIX)0), Min(sm_pixPolygonSizeU+16, sm_mexWidth >>iMipLevel));
    pixMaxV = Min( Max(pixMaxV, (PIX)0), Min(sm_pixPolygonSizeV+16, sm_mexHeight>>iMipLevel));
  }
  // all done
  lr.lr_pixMinU = pixMinU;
  lr.lr_pixMinV = pixMinV;
  lr.lr_pixSizeU = pixMaxU-pixMinU;
  lr.lr_pixSizeV = pixMaxV-pixMinV;
  ASSERT(lr.lr_pixSizeU>=0);
  ASSERT(lr.lr_pixSizeV>=0);
}


// check if all layers are up to date
void CBrushShadowMap::CheckLayersUpToDate(void)
{
#ifndef PS2_ROOM_VIEWER
  // do nothing if the shadow map is not cached at all or hasn't got any animating lights
  if( ((DynamicPixels()==NULL || (sm_ulFlags&SMF_DYNAMICBLACK))
   && !(sm_ulFlags&SMF_ANIMATINGLIGHTS))
   ||   !HasCachedShadow()) return;

  // for each layer
  FOREACHINLIST( CBrushShadowLayer, bsl_lnInShadowMap, bsm_lhLayers, itbsl)
  { // ignore if the layer is all dark
    CBrushShadowLayer &bsl = *itbsl;
    if( bsl.bsl_ulFlags&BSLF_ALLDARK) continue;
    // light source must be valid
    ASSERT( bsl.bsl_plsLightSource!=NULL);
    if( bsl.bsl_plsLightSource==NULL) continue;
    CLightSource &ls = *bsl.bsl_plsLightSource;
    // if the layer is not up to date
    if( bsl.bsl_colLastAnim != ls.GetLightColor()) {
      // invalidate entire shadow map
      Invalidate( ls.ls_ulFlags&LSF_DYNAMIC);
      if( !(ls.ls_ulFlags&LSF_DYNAMIC)) return;
    }
  }
#endif
}


// test if there is any dynamic layer
BOOL CBrushShadowMap::HasDynamicLayers(void)
{
  // for each layer
  FOREACHINLIST( CBrushShadowLayer, bsl_lnInShadowMap, bsm_lhLayers, itbsl)
  { // light source must be valid
    ASSERT( itbsl->bsl_plsLightSource!=NULL);
    if( itbsl->bsl_plsLightSource==NULL) continue;
    CLightSource &ls = *itbsl->bsl_plsLightSource;
    // if the layer is dynamic, it has
    if( ls.ls_ulFlags&LSF_DYNAMIC) return TRUE;
  }
  // hasn't
  return FALSE;
}



// returns TRUE if shadowmap is all flat along with colFlat variable set to that color
#ifndef PS2_ROOM_VIEWER
BOOL CBrushShadowMap::IsShadowFlat( COLOR &colFlat)
{
  if (GetBakedColor(colFlat)) return TRUE;
  // fail if flat shadows are not allowed
  extern INDEX shd_bAllowFlats;
  extern INDEX shd_iForceFlats;
  shd_iForceFlats = Clamp( shd_iForceFlats, (INDEX)0, (INDEX)2);
  if( !shd_bAllowFlats && shd_iForceFlats<1) return FALSE;

  COLOR col;
  UBYTE ubR,ubG,ubB, ubR1,ubG1,ubB1;
  SLONG slR=0,slG=0,slB=0;
  //INDEX ctPointLights=0;
  CBrushPolygon *pbpo = GetBrushPolygon();

  // if the shadowmap is not using the shading mode
  if (pbpo->bpo_bppProperties.bpp_ubShadowBlend != BPT_BLEND_SHADE) {
    // it must not be flat
    return FALSE;
  }

  // initial color is sector color
  col = AdjustColor( pbpo->bpo_pbscSector->bsc_colAmbient, _slShdHueShift, _slShdSaturation);
  ColorToRGB( col, ubR,ubG,ubB);
  slR += ubR;  slG += ubG;  slB += ubB; 

  // if gradient layer is present
  const ULONG ulGradientType = pbpo->bpo_bppProperties.bpp_ubGradientType;
  if( ulGradientType>0)
  { 
    CGradientParameters gp;
    CEntity *pen = pbpo->bpo_pbscSector->bsc_pbmBrushMip->bm_pbrBrush->br_penEntity;
    if( pen!=NULL && pen->GetGradient( ulGradientType, gp)) {
      // shadowmap cannot be flat
      if( shd_iForceFlats<1) return FALSE;
      // unless it has been forced
      ColorToRGB( gp.gp_col0, ubR, ubG, ubB);
      ColorToRGB( gp.gp_col1, ubR1,ubG1,ubB1);
      const SLONG slAvgR = ((ULONG)ubR + ubR1) /2;
      const SLONG slAvgG = ((ULONG)ubG + ubG1) /2;
      const SLONG slAvgB = ((ULONG)ubB + ubB1) /2;
      if( gp.gp_bDark) { slR -= slAvgR;  slG -= slAvgG;  slB -= slAvgB; }
      else             { slR += slAvgR;  slG += slAvgG;  slB += slAvgB; }
    }
  }

  // for each layer
  BOOL bDirLightApplied = FALSE;
  FOREACHINLIST( CBrushShadowLayer, bsl_lnInShadowMap, bsm_lhLayers, itbsl)
  { 
    // skip dynamic layers
    CBrushShadowLayer &bsl = *itbsl;
    CLightSource &ls = *bsl.bsl_plsLightSource;
    if( ls.ls_ulFlags&LSF_DYNAMIC) continue;

    // if light is directional 
    if( ls.ls_ulFlags&LSF_DIRECTIONAL)
    {
      // fail if calculated and not all dark or all light
      if( (bsl.bsl_ulFlags&BSLF_CALCULATED) && !(bsl.bsl_ulFlags&(BSLF_ALLDARK|BSLF_ALLLIGHT))) {
        // but only if flats have not been forced!
        if( shd_iForceFlats<1) return FALSE;
      }

      // if polygon allows directional light ambient component
      if( pbpo->bpo_ulFlags&BPOF_HASDIRECTIONALAMBIENT) {
        // mix in ambient color
        col = AdjustColor( ls.GetLightAmbient(), _slShdHueShift, _slShdSaturation);
        ColorToRGB( col, ubR,ubG,ubB);
        slR += ubR;  slG += ubG;  slB += ubB; 
      }
      // done with this layer if it's all dark, or all light but without directional component
      if( (bsl.bsl_ulFlags&BSLF_ALLDARK) || !(pbpo->bpo_ulFlags&BPOF_HASDIRECTIONALLIGHT)) continue;

      // layer is all light, so calculate intensity
      col = ls.GetLightColor();
      if( !(pbpo->bpo_ulFlags&BPOF_NOPLANEDIFFUSION)) {
        FLOAT3D vLightDirection;
        AnglesToDirectionVector( ls.ls_penEntity->GetPlacement().pl_OrientationAngle, vLightDirection);
        const FLOAT fIntensity = -((pbpo->bpo_pbplPlane->bpl_plAbsolute)%vLightDirection);
        // done if polygon is turn away from light source (we already added ambient component)
        if( fIntensity<0.01f) continue;
        ULONG ulIntensity = NormFloatToByte(fIntensity);
        ulIntensity = (ulIntensity<<CT_RSHIFT) | (ulIntensity<<CT_GSHIFT) | (ulIntensity<<CT_BSHIFT);
        col = MulColors( col, ulIntensity);
      }
      // determine and add light color
      col = AdjustColor( col, _slShdHueShift, _slShdSaturation);
      ColorToRGB( col, ubR,ubG,ubB);
      slR += ubR;  slG += ubG;  slB += ubB; 
      bDirLightApplied = TRUE;
    }

    // if light is point
    else
    {
      // just fail if layer isn't all dark
      if( !(bsl.bsl_ulFlags&BSLF_ALLDARK)) {
        // and flat shadows aren't forced
        if( shd_iForceFlats<1) return FALSE;
      }
    }
  }

  // fake directional light if needed and allowed
  if( shd_iForceFlats>0 && !bDirLightApplied) {
    FLOAT3D vLightDir;
    vLightDir(1) = -3.0f;
    vLightDir(2) = -2.0f;
    vLightDir(3) = -1.0f;
    vLightDir.Normalize();
    const FLOAT fIntensity = -((pbpo->bpo_pbplPlane->bpl_plAbsolute)%vLightDir);
    if( fIntensity>0.01f) {
      const UBYTE ubGray = NormFloatToByte(fIntensity*0.49f);
      slR += ubGray;  slG += ubGray;  slB += ubGray; 
    }
  }
  // done - phew, layer is flat
  slR = Clamp( slR, (SLONG)0, (SLONG)255);
  slG = Clamp( slG, (SLONG)0, (SLONG)255);
  slB = Clamp( slB, (SLONG)0, (SLONG)255);
  colFlat = RGBToColor(slR,slG,slB);
  return TRUE;
}
#else
BOOL CBrushShadowMap::IsShadowFlat(COLOR &color)
{
  color = C_WHITE;
  return TRUE;
}
#endif



// get amount of memory used by this object
SLONG CBrushShadowMap::GetUsedMemory(void)
{
  // basic size of class
  SLONG slUsedMemory = sizeof(CBrushShadowMap);
#ifdef PLATFORM_DREAMCAST
  if (GetDrawState()) slUsedMemory += sizeof(DrawState);
#endif

  // add polyhon mask (if any)
  if( bsm_pubPolygonMask!=NULL) {
    // loop and add mip-maps
    SLONG slPolyMaskSize = 0;
    PIX pixPolySizeU = sm_pixPolygonSizeU;
    PIX pixPolySizeV = sm_pixPolygonSizeV;
    while( pixPolySizeU>0 && pixPolySizeV>0) {
      slPolyMaskSize += pixPolySizeU * pixPolySizeV;
      pixPolySizeU  >>= 1;
      pixPolySizeV  >>= 1;
    }
    // sum it up
    slUsedMemory += (slPolyMaskSize+8) /8; // bit mask!
  }

  // loop thru layers and add 'em too
  FOREACHINLIST( CBrushShadowLayer, bsl_lnInShadowMap, bsm_lhLayers, itbsl) { // count shadow layers
    CBrushShadowLayer &bsl = *itbsl;
    slUsedMemory += sizeof(CBrushShadowLayer);
    if (bsl.HasMask()) {
      const CBrushShadowLayer::Rectangle rectangle = bsl.GetRectangle();
      slUsedMemory += rectangle.sizeU * rectangle.sizeV / 8;
    }
  }

  // done
  return slUsedMemory;
}
