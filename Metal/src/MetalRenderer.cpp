#include "pointloom/metal/MetalRenderer.hpp"

#include <dispatch/dispatch.h>

#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <string>

#include "ShaderTypes.hpp"
#include "pointloom/render/ColorTables.hpp"

namespace pointloom::metal {

// Defined in the generated PointLoomShaderLibrary.cpp (embedded .metallib).
extern const uint8_t kShaderLibrary[];
extern const size_t kShaderLibrarySize;

namespace {

constexpr size_t kOverlayBatch = 80;  // 80 x 48 bytes stays under setVertexBytes' 4 KB

std::string describe(NS::Error* error) {
  if (error == nullptr || error->localizedDescription() == nullptr) return "unknown error";
  return error->localizedDescription()->utf8String();
}

NS::String* str(const char* s) { return NS::String::string(s, NS::UTF8StringEncoding); }

NS::SharedPtr<MTL::Library> loadEmbeddedLibrary(MTL::Device* device) {
  dispatch_data_t data = dispatch_data_create(kShaderLibrary, kShaderLibrarySize, nullptr,
                                              DISPATCH_DATA_DESTRUCTOR_DEFAULT);
  NS::Error* error = nullptr;
  NS::SharedPtr<MTL::Library> library = NS::TransferPtr(device->newLibrary(data, &error));
  dispatch_release(data);
  if (!library) throw std::runtime_error("cannot load the embedded Metal library: " + describe(error));
  return library;
}

NS::SharedPtr<MTL::Function> function(MTL::Library* library, const char* name) {
  NS::SharedPtr<MTL::Function> fn = NS::TransferPtr(library->newFunction(str(name)));
  if (!fn) throw std::runtime_error(std::string("missing shader function ") + name);
  return fn;
}

struct PipelineSpec {
  const char* label;
  const char* vertex;
  const char* fragment;
  MTL::PixelFormat color;
  MTL::PixelFormat depth;
  bool blend = false;
};

NS::SharedPtr<MTL::RenderPipelineState> makePipeline(MTL::Device* device, MTL::Library* library,
                                                     const PipelineSpec& spec) {
  NS::SharedPtr<MTL::Function> vertexFn = function(library, spec.vertex);
  NS::SharedPtr<MTL::Function> fragmentFn = function(library, spec.fragment);
  NS::SharedPtr<MTL::RenderPipelineDescriptor> desc = NS::TransferPtr(MTL::RenderPipelineDescriptor::alloc()->init());
  desc->setLabel(str(spec.label));
  desc->setVertexFunction(vertexFn.get());
  desc->setFragmentFunction(fragmentFn.get());
  MTL::RenderPipelineColorAttachmentDescriptor* color = desc->colorAttachments()->object(0);
  color->setPixelFormat(spec.color);
  if (spec.blend) {
    // Straight alpha, blended in gamma space like the dimming (SPEC 7.4).
    color->setBlendingEnabled(true);
    color->setRgbBlendOperation(MTL::BlendOperationAdd);
    color->setAlphaBlendOperation(MTL::BlendOperationAdd);
    color->setSourceRGBBlendFactor(MTL::BlendFactorSourceAlpha);
    color->setDestinationRGBBlendFactor(MTL::BlendFactorOneMinusSourceAlpha);
    color->setSourceAlphaBlendFactor(MTL::BlendFactorOne);
    color->setDestinationAlphaBlendFactor(MTL::BlendFactorOneMinusSourceAlpha);
  }
  desc->setDepthAttachmentPixelFormat(spec.depth);
  NS::Error* error = nullptr;
  NS::SharedPtr<MTL::RenderPipelineState> state = NS::TransferPtr(device->newRenderPipelineState(desc.get(), &error));
  if (!state) throw std::runtime_error(std::string("cannot create the pipeline ") + spec.label + ": " + describe(error));
  return state;
}

NS::SharedPtr<MTL::DepthStencilState> makeDepthState(MTL::Device* device, MTL::CompareFunction compare, bool write) {
  NS::SharedPtr<MTL::DepthStencilDescriptor> desc = NS::TransferPtr(MTL::DepthStencilDescriptor::alloc()->init());
  desc->setDepthCompareFunction(compare);
  desc->setDepthWriteEnabled(write);
  NS::SharedPtr<MTL::DepthStencilState> state = NS::TransferPtr(device->newDepthStencilState(desc.get()));
  if (!state) throw std::runtime_error("cannot create a depth state");
  return state;
}

FrameUniforms frameUniforms(const RenderSceneSnapshot& snapshot) {
  FrameUniforms frame{};
  std::memcpy(frame.projection, snapshot.projection.m, sizeof(frame.projection));
  std::memcpy(frame.viewRotation, snapshot.viewRotation.m, sizeof(frame.viewRotation));
  frame.viewportSizePx[0] = static_cast<float>(snapshot.viewportWidthPx);
  frame.viewportSizePx[1] = static_cast<float>(snapshot.viewportHeightPx);
  frame.pointSizePx = snapshot.pointSizePx;
  return frame;
}

CloudUniforms cloudUniforms(const DrawCloud& cloud) {
  CloudUniforms u{};
  u.originRel[0] = cloud.originRel[0];
  u.originRel[1] = cloud.originRel[1];
  u.originRel[2] = cloud.originRel[2];
  u.solidColor[0] = cloud.solidColor.r / 255.0f;
  u.solidColor[1] = cloud.solidColor.g / 255.0f;
  u.solidColor[2] = cloud.solidColor.b / 255.0f;
  u.solidColor[3] = 1.0f;
  u.heightLow = cloud.heightLowLocal;
  const float heightRange = cloud.heightHighLocal - cloud.heightLowLocal;
  u.heightInvRange = heightRange > 0.0f ? 1.0f / heightRange : 1.0f;
  u.intensityLow = cloud.intensityLow;
  const float intensityRange = cloud.intensityHigh - cloud.intensityLow;
  u.intensityInvRange = intensityRange > 0.0f ? 1.0f / intensityRange : 1.0f;
  u.brightness = cloud.dimmed ? kDimBrightness : 1.0f;
  u.colorMode = static_cast<uint32_t>(cloud.colorMode);
  u.pickIdBase = cloud.pickIdBase;
  u.labelPalette = cloud.labelPalette == LabelPalette::Asprs ? 1u : 0u;
  return u;
}

uint64_t capacityOf(const MTL::Buffer* buffer, size_t stride) {
  return buffer != nullptr ? buffer->length() / stride : 0;
}

}  // namespace

BackgroundColor Background::at(double y, double height) const noexcept {
  const double t = height > 0.0 ? std::clamp((y + 0.5) / height, 0.0, 1.0) : 0.0;
  return {top.r + (bottom.r - top.r) * t, top.g + (bottom.g - top.g) * t, top.b + (bottom.b - top.b) * t};
}

MetalRenderer::MetalRenderer(MTL::Device* device, MTL::PixelFormat colorFormat, MTL::PixelFormat depthFormat)
    : device_(NS::RetainPtr(device)), colorFormat_(colorFormat), depthFormat_(depthFormat) {
  NS::SharedPtr<NS::AutoreleasePool> pool = NS::TransferPtr(NS::AutoreleasePool::alloc()->init());
  NS::SharedPtr<MTL::Library> library = loadEmbeddedLibrary(device);
  MTL::Library* lib = library.get();
  pointSquare_ = makePipeline(device, lib, {"Points", "pointVertex", "pointFragment", colorFormat_, depthFormat_});
  pointRound_ = makePipeline(device, lib, {"Round points", "pointVertex", "pointFragmentRound", colorFormat_, depthFormat_});
  pickSquare_ = makePipeline(device, lib,
                             {"Pick", "pickVertex", "pickFragment", MTL::PixelFormatR32Uint, MTL::PixelFormatDepth32Float});
  pickRound_ = makePipeline(device, lib, {"Round pick", "pickVertex", "pickFragmentRound", MTL::PixelFormatR32Uint,
                                          MTL::PixelFormatDepth32Float});
  backgroundPipeline_ =
      makePipeline(device, lib, {"Background", "backgroundVertex", "backgroundFragment", colorFormat_, depthFormat_});
  overlayPipeline_ =
      makePipeline(device, lib, {"Overlay", "overlayVertex", "overlayFragment", colorFormat_, depthFormat_, true});
  edlPipeline_ = makePipeline(
      device, lib, {"Eye-Dome Lighting", "backgroundVertex", "edlFragment", colorFormat_, MTL::PixelFormatInvalid, true});
  overlayPostPipeline_ = makePipeline(
      device, lib, {"Overlay after EDL", "overlayVertex", "overlayFragment", colorFormat_, MTL::PixelFormatInvalid, true});
  // Reverse-Z: strict > for single/first cloud; >= only for later overlay clouds
  // so coincident points in sparser overlays win ties without changing single-cloud order.
  depthTest_ = makeDepthState(device, MTL::CompareFunctionGreater, true);
  depthTestOverlay_ = makeDepthState(device, MTL::CompareFunctionGreaterEqual, true);
  depthIgnore_ = makeDepthState(device, MTL::CompareFunctionAlways, false);

  // Every ramp and palette, defined once in the core (ColorTables).
  auto buildPalette = [&](CanvasTheme canvasTheme) {
    const color::Theme& theme = color::theme(canvasTheme);
    std::vector<uint8_t> table(static_cast<size_t>(kPaletteEntries) * 4, 255);
    auto put = [&](uint32_t index, Color8 c) {
      table[index * 4 + 0] = c.r;
      table[index * 4 + 1] = c.g;
      table[index * 4 + 2] = c.b;
    };
    for (uint32_t i = 0; i < color::kRampSize; ++i) {
      put(kPaletteHeightOffset + i, theme.heightRamp[i]);
      put(kPaletteIntensityOffset + i, theme.intensityRamp[i]);
    }
    for (uint32_t i = 0; i < color::kCategoricalSize; ++i) put(kPaletteCategoricalOffset + i, theme.categorical[i]);
    for (uint32_t i = 0; i < color::kAsprsSize; ++i) put(kPaletteAsprsOffset + i, theme.asprs[i]);
    return NS::TransferPtr(device->newBuffer(table.data(), table.size(), MTL::ResourceStorageModeShared));
  };
  auto toBackground = [](const color::BackgroundGradient& g) {
    return Background{
        {g.top.r / 255.0, g.top.g / 255.0, g.top.b / 255.0},
        {g.bottom.r / 255.0, g.bottom.g / 255.0, g.bottom.b / 255.0},
    };
  };
  background = toBackground(color::theme(CanvasTheme::Dark).background);
  lightBackground = toBackground(color::theme(CanvasTheme::Light).background);
  palette_ = buildPalette(CanvasTheme::Dark);
  paletteLight_ = buildPalette(CanvasTheme::Light);
  const uint8_t zeros[16] = {};
  empty_ = NS::TransferPtr(device->newBuffer(zeros, sizeof(zeros), MTL::ResourceStorageModeShared));
  if (!palette_ || !paletteLight_ || !empty_) throw std::runtime_error("cannot create the palette buffers");
}

void MetalRenderer::encode(const RenderSceneSnapshot& snapshot, const MetalAllocator& allocator,
                           MTL::CommandBuffer* commandBuffer, MTL::RenderPassDescriptor* pass,
                           uint32_t leftPx, uint32_t topPx) const {
  MTL::RenderPassColorAttachmentDescriptor* color = pass->colorAttachments()->object(0);
  color->setLoadAction(MTL::LoadActionClear);
  color->setStoreAction(MTL::StoreActionStore);
  const Background& activeBg = backgroundFor(snapshot.theme);
  color->setClearColor(MTL::ClearColor::Make(activeBg.top.r, activeBg.top.g, activeBg.top.b, 1.0));
  MTL::RenderPassDepthAttachmentDescriptor* depth = pass->depthAttachment();
  // Eye-Dome Lighting reads the depth after the points, so it must be kept.
  MTL::Texture* depthTexture = depth->texture();
  const bool edl = snapshot.edl.enabled && !snapshot.clouds.empty() && depthTexture != nullptr &&
                   (depthTexture->usage() & MTL::TextureUsageShaderRead) != 0 &&
                   depthTexture->storageMode() != MTL::StorageModeMemoryless;
  depth->setLoadAction(MTL::LoadActionClear);
  depth->setStoreAction(edl ? MTL::StoreActionStore : MTL::StoreActionDontCare);
  depth->setClearDepth(0.0);  // reverse-Z: far is 0

  MTL::RenderCommandEncoder* encoder = commandBuffer->renderCommandEncoder(pass);
  if (encoder == nullptr) return;
  encoder->setLabel(str("PointLoom frame"));

  // Background gradient.
  BackgroundUniforms bg{};
  bg.top[0] = static_cast<float>(activeBg.top.r);
  bg.top[1] = static_cast<float>(activeBg.top.g);
  bg.top[2] = static_cast<float>(activeBg.top.b);
  bg.top[3] = 1.0f;
  bg.bottom[0] = static_cast<float>(activeBg.bottom.r);
  bg.bottom[1] = static_cast<float>(activeBg.bottom.g);
  bg.bottom[2] = static_cast<float>(activeBg.bottom.b);
  bg.bottom[3] = 1.0f;
  bg.heightPx = static_cast<float>(color->texture()->height());
  bg.widthPx = static_cast<float>(color->texture()->width());
  bg.radialStrength = snapshot.theme == CanvasTheme::Light ? 0.06f : 0.0f;
  encoder->setRenderPipelineState(backgroundPipeline_.get());
  encoder->setDepthStencilState(depthIgnore_.get());
  encoder->setFragmentBytes(&bg, sizeof(bg), 0);
  encoder->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(3));

  // During live resize the drawable can still be the previous size. Never
  // submit an out-of-bounds scissor or stretch a frame to a different aspect.
  const NS::UInteger width = snapshot.viewportWidthPx, height = snapshot.viewportHeightPx;
  if (width == 0 || height == 0 || leftPx + width > color->texture()->width() ||
      topPx + height > color->texture()->height()) {
    encoder->endEncoding();
    return;
  }
  encoder->setViewport({double(leftPx), double(topPx), double(width), double(height), 0.0, 1.0});
  encoder->setScissorRect({leftPx, topPx, width, height});
  const FrameUniforms frame = frameUniforms(snapshot);
  if (!snapshot.clouds.empty()) {
    encoder->setRenderPipelineState(snapshot.roundPoints ? pointRound_.get() : pointSquare_.get());
    encoder->setVertexBytes(&frame, sizeof(frame), kBufferFrame);
    MTL::Buffer* activePalette = snapshot.theme == CanvasTheme::Light ? paletteLight_.get() : palette_.get();
    encoder->setVertexBuffer(activePalette, 0, kBufferPalette);

    for (size_t ci = 0; ci < snapshot.clouds.size(); ++ci) {
      const DrawCloud& cloud = snapshot.clouds[ci];
      encoder->setDepthStencilState(ci == 0 ? depthTest_.get() : depthTestOverlay_.get());
      MTL::Buffer* positions = allocator.buffer(cloud.positions);
      if (positions == nullptr || cloud.pointCount == 0) continue;
      uint64_t count = std::min(cloud.pointCount, capacityOf(positions, sizeof(PackedPosition)));
      MTL::Buffer* intensity = cloud.intensity != 0 ? allocator.buffer(cloud.intensity) : nullptr;
      MTL::Buffer* rgba = cloud.rgba != 0 ? allocator.buffer(cloud.rgba) : nullptr;
      MTL::Buffer* label = cloud.label != 0 ? allocator.buffer(cloud.label) : nullptr;
      // The mode reads one attribute; never past its end.
      switch (cloud.colorMode) {
        case ColorMode::Intensity: count = std::min(count, capacityOf(intensity, sizeof(IntensityValue))); break;
        case ColorMode::Rgb: count = std::min(count, capacityOf(rgba, sizeof(Rgba8))); break;
        case ColorMode::Label: count = std::min(count, capacityOf(label, sizeof(LabelValue))); break;
        default: break;
      }
      if (count == 0) continue;
      const CloudUniforms uniforms = cloudUniforms(cloud);
      encoder->setVertexBuffer(positions, 0, kBufferPositions);
      encoder->setVertexBuffer(intensity != nullptr ? intensity : empty_.get(), 0, kBufferIntensity);
      encoder->setVertexBuffer(rgba != nullptr ? rgba : empty_.get(), 0, kBufferRgba);
      encoder->setVertexBuffer(label != nullptr ? label : empty_.get(), 0, kBufferLabel);
      encoder->setVertexBytes(&uniforms, sizeof(uniforms), kBufferCloud);
      encoder->drawPrimitives(MTL::PrimitiveTypePoint, NS::UInteger(0), NS::UInteger(count));
    }
  }

  if (edl) {
    // A second pass on the same colour target, reading the stored depth.
    encoder->endEncoding();
    NS::SharedPtr<MTL::RenderPassDescriptor> post = NS::TransferPtr(MTL::RenderPassDescriptor::alloc()->init());
    MTL::RenderPassColorAttachmentDescriptor* target = post->colorAttachments()->object(0);
    target->setTexture(color->texture());
    target->setLoadAction(MTL::LoadActionLoad);
    target->setStoreAction(MTL::StoreActionStore);
    encoder = commandBuffer->renderCommandEncoder(post.get());
    if (encoder == nullptr) return;
    encoder->setLabel(str("PointLoom Eye-Dome Lighting"));
    encoder->setViewport({double(leftPx), double(topPx), double(width), double(height), 0.0, 1.0});
    encoder->setScissorRect({leftPx, topPx, width, height});
    EdlUniforms u{};
    u.viewMin[0] = static_cast<float>(leftPx);
    u.viewMin[1] = static_cast<float>(topPx);
    u.viewMax[0] = static_cast<float>(leftPx + width);
    u.viewMax[1] = static_cast<float>(topPx + height);
    u.radiusPx = std::max(snapshot.edl.radiusPx, 1.0f);
    u.strength = snapshot.edl.strength;
    u.backgroundStep = snapshot.edl.backgroundStep;
    u.slopeThreshold = snapshot.edl.slopeThreshold;
    encoder->setRenderPipelineState(edlPipeline_.get());
    encoder->setFragmentTexture(depthTexture, 0);
    encoder->setFragmentBytes(&u, sizeof(u), 0);
    encoder->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(3));
  }

  // Overlays on top: pivot marker and axis gizmo (never shaded by EDL).
  if (!snapshot.overlay.empty()) {
    encoder->setRenderPipelineState(edl ? overlayPostPipeline_.get() : overlayPipeline_.get());
    if (!edl) encoder->setDepthStencilState(depthIgnore_.get());
    encoder->setVertexBytes(&frame, sizeof(frame), kBufferFrame);
    OverlayLineGpu batch[kOverlayBatch];
    for (size_t first = 0; first < snapshot.overlay.size(); first += kOverlayBatch) {
      const size_t n = std::min(kOverlayBatch, snapshot.overlay.size() - first);
      for (size_t i = 0; i < n; ++i) {
        const OverlayLine& l = snapshot.overlay[first + i];
        OverlayLineGpu& g = batch[i];
        g = OverlayLineGpu{};
        g.p0[0] = l.x0;
        g.p0[1] = l.y0;
        g.p1[0] = l.x1;
        g.p1[1] = l.y1;
        g.color[0] = l.color.r / 255.0f;
        g.color[1] = l.color.g / 255.0f;
        g.color[2] = l.color.b / 255.0f;
        g.color[3] = std::clamp(l.alpha, 0.0f, 1.0f);
        g.widthPx = l.widthPx;
      }
      encoder->setVertexBytes(batch, n * sizeof(OverlayLineGpu), kBufferOverlayLines);
      encoder->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(6), NS::UInteger(n));
    }
  }
  encoder->endEncoding();
}

bool MetalRenderer::ensurePickTargets(uint32_t width, uint32_t height) {
  if (pickIds_ && pickIds_->width() == width && pickIds_->height() == height) return true;
  pickIds_.reset();
  pickDepth_.reset();
  NS::SharedPtr<MTL::TextureDescriptor> ids = NS::RetainPtr(
      MTL::TextureDescriptor::texture2DDescriptor(MTL::PixelFormatR32Uint, width, height, false));
  ids->setUsage(MTL::TextureUsageRenderTarget);
  ids->setStorageMode(MTL::StorageModePrivate);
  NS::SharedPtr<MTL::TextureDescriptor> depth = NS::RetainPtr(
      MTL::TextureDescriptor::texture2DDescriptor(MTL::PixelFormatDepth32Float, width, height, false));
  depth->setUsage(MTL::TextureUsageRenderTarget);
  depth->setStorageMode(MTL::StorageModePrivate);
  pickIds_ = NS::TransferPtr(device_->newTexture(ids.get()));
  pickDepth_ = NS::TransferPtr(device_->newTexture(depth.get()));
  return pickIds_ && pickDepth_;
}

std::vector<PickTicket> MetalRenderer::encodePicks(const RenderSceneSnapshot& snapshot, const MetalAllocator& allocator,
                                                   MTL::CommandBuffer* commandBuffer) {
  std::vector<PickTicket> tickets;
  const uint32_t width = snapshot.viewportWidthPx, height = snapshot.viewportHeightPx;
  for (const PickRequest& request : snapshot.picks) {
    PickTicket ticket;
    ticket.header.pickRequestId = request.pickRequestId;
    ticket.header.viewRequestId = request.viewRequestId;
    // The N x N window around the target, clipped to the viewport.
    const int64_t half = request.windowPx / 2;
    const int64_t x0 = std::max<int64_t>(0, static_cast<int64_t>(request.xPx) - half);
    const int64_t y0 = std::max<int64_t>(0, static_cast<int64_t>(request.yPx) - half);
    const int64_t x1 = std::min<int64_t>(width, static_cast<int64_t>(request.xPx) + half + 1);
    const int64_t y1 = std::min<int64_t>(height, static_cast<int64_t>(request.yPx) + half + 1);
    if (x1 <= x0 || y1 <= y0 || snapshot.clouds.empty() || !ensurePickTargets(width, height)) {
      ticket.header.failed = true;
      tickets.push_back(std::move(ticket));
      continue;
    }
    ticket.header.originXPx = static_cast<uint32_t>(x0);
    ticket.header.originYPx = static_cast<uint32_t>(y0);
    ticket.header.width = static_cast<uint32_t>(x1 - x0);
    ticket.header.height = static_cast<uint32_t>(y1 - y0);
    const NS::UInteger rowBytes = NS::UInteger(ticket.header.width) * sizeof(uint32_t);
    ticket.buffer = NS::TransferPtr(
        device_->newBuffer(rowBytes * ticket.header.height, MTL::ResourceStorageModeShared));
    if (!ticket.buffer) {
      ticket.header.failed = true;
      tickets.push_back(std::move(ticket));
      continue;
    }

    NS::SharedPtr<MTL::RenderPassDescriptor> pass = NS::TransferPtr(MTL::RenderPassDescriptor::alloc()->init());
    MTL::RenderPassColorAttachmentDescriptor* color = pass->colorAttachments()->object(0);
    color->setTexture(pickIds_.get());
    color->setLoadAction(MTL::LoadActionClear);
    color->setStoreAction(MTL::StoreActionStore);
    color->setClearColor(MTL::ClearColor::Make(0.0, 0.0, 0.0, 0.0));  // id 0: no point
    MTL::RenderPassDepthAttachmentDescriptor* depth = pass->depthAttachment();
    depth->setTexture(pickDepth_.get());
    depth->setLoadAction(MTL::LoadActionClear);
    depth->setStoreAction(MTL::StoreActionDontCare);
    depth->setClearDepth(0.0);  // reverse-Z

    MTL::RenderCommandEncoder* encoder = commandBuffer->renderCommandEncoder(pass.get());
    if (encoder == nullptr) {
      ticket.header.failed = true;
      tickets.push_back(std::move(ticket));
      continue;
    }
    encoder->setLabel(str("PointLoom pick"));
    encoder->setRenderPipelineState(snapshot.roundPoints ? pickRound_.get() : pickSquare_.get());
    MTL::ScissorRect scissor{NS::UInteger(x0), NS::UInteger(y0), NS::UInteger(x1 - x0), NS::UInteger(y1 - y0)};
    encoder->setScissorRect(scissor);
    const FrameUniforms frame = frameUniforms(snapshot);
    encoder->setVertexBytes(&frame, sizeof(frame), kBufferFrame);
    for (size_t ci = 0; ci < snapshot.clouds.size(); ++ci) {
      const DrawCloud& cloud = snapshot.clouds[ci];
      encoder->setDepthStencilState(ci == 0 ? depthTest_.get() : depthTestOverlay_.get());
      MTL::Buffer* positions = allocator.buffer(cloud.positions);
      if (positions == nullptr || cloud.pickPointCount == 0) continue;
      const uint64_t count = std::min(cloud.pickPointCount, capacityOf(positions, sizeof(PackedPosition)));
      const CloudUniforms uniforms = cloudUniforms(cloud);
      encoder->setVertexBuffer(positions, 0, kBufferPositions);
      encoder->setVertexBytes(&uniforms, sizeof(uniforms), kBufferCloud);
      encoder->drawPrimitives(MTL::PrimitiveTypePoint, NS::UInteger(0), NS::UInteger(count));
    }
    encoder->endEncoding();

    MTL::BlitCommandEncoder* blit = commandBuffer->blitCommandEncoder();
    blit->copyFromTexture(pickIds_.get(), 0, 0, MTL::Origin::Make(NS::UInteger(x0), NS::UInteger(y0), 0),
                          MTL::Size::Make(NS::UInteger(x1 - x0), NS::UInteger(y1 - y0), 1), ticket.buffer.get(), 0,
                          rowBytes, rowBytes * ticket.header.height);
    blit->endEncoding();
    tickets.push_back(std::move(ticket));
  }
  return tickets;
}

PickReadback MetalRenderer::readPick(const PickTicket& ticket) {
  PickReadback readback = ticket.header;
  if (readback.failed || !ticket.buffer) {
    readback.failed = true;
    return readback;
  }
  const size_t count = static_cast<size_t>(readback.width) * readback.height;
  readback.ids.resize(count);
  std::memcpy(readback.ids.data(), ticket.buffer->contents(), count * sizeof(uint32_t));
  return readback;
}

}  // namespace pointloom::metal
