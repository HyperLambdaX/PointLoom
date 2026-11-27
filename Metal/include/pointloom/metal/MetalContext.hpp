#pragma once

// Owns the Metal device and command queue. metal-cpp objects are held through
// NS::SharedPtr (RAII reference counting, never manual retain/release).

#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>
#include <memory>

namespace pointloom::metal {

class MetalContext {
 public:
  /// Returns nullptr when the machine has no Metal device.
  static std::unique_ptr<MetalContext> createDefault();

  MTL::Device* device() const noexcept { return device_.get(); }
  MTL::CommandQueue* queue() const noexcept { return queue_.get(); }

 private:
  MetalContext(NS::SharedPtr<MTL::Device> device, NS::SharedPtr<MTL::CommandQueue> queue);
  NS::SharedPtr<MTL::Device> device_;
  NS::SharedPtr<MTL::CommandQueue> queue_;
};

}  // namespace pointloom::metal
