#include "pointloom/metal/MetalContext.hpp"

#include <utility>

namespace pointloom::metal {

MetalContext::MetalContext(NS::SharedPtr<MTL::Device> device, NS::SharedPtr<MTL::CommandQueue> queue)
    : device_(std::move(device)), queue_(std::move(queue)) {}

std::unique_ptr<MetalContext> MetalContext::createDefault() {
  NS::SharedPtr<MTL::Device> device = NS::TransferPtr(MTL::CreateSystemDefaultDevice());
  if (!device) return nullptr;
  NS::SharedPtr<MTL::CommandQueue> queue = NS::TransferPtr(device->newCommandQueue());
  if (!queue) return nullptr;
  return std::unique_ptr<MetalContext>(new MetalContext(std::move(device), std::move(queue)));
}

}  // namespace pointloom::metal
