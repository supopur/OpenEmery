// The Metal ray backend: one acceleration structure per mesh, kept, and an instance structure
// rebuilt for each update. Every submission is waited for with a time limit, so a buffer is
// never written while the GPU may still read it.
#include "oe/drivers/ray_device.hpp"

#include "oe/render/ray_shared.h"
#include "shaders.generated.hpp"

#import <Metal/Metal.h>

#include <algorithm>
#include <cstring>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace oe::drivers {
namespace {

constexpr std::size_t kChunk = 65536;         // rays of one submission
constexpr std::size_t kBuildChunk = 250000;   // triangles of one build submission
constexpr std::int64_t kTimeout = 5000000000; // ns

static_assert(sizeof(render::Ray) == 32 && sizeof(render::RayHit) == 8 && sizeof(render::RayFace) == 32);
static_assert(sizeof(Vec3) == 12);

class MetalRays final : public render::RayBackend {
  public:
    struct Mesh {
        id<MTLBuffer> vertices, indices;
        id<MTLAccelerationStructure> blas;
        NSUInteger triangles = 0;
        bool opaque = true, dirty = true, changed = false;
    };

    id<MTLDevice> device;
    id<MTLCommandQueue> queue;
    id<MTLComputePipelineState> pipeline;

    std::unordered_map<std::uint32_t, Mesh> meshes;
    std::unordered_set<std::uint32_t> pending;
    id<MTLBuffer> scratch_, instances_, face_offsets_, faces_, masks_, sun_, rays_, hits_;
    id<MTLAccelerationStructure> top_;
    NSMutableArray<id<MTLAccelerationStructure>>* blases_ = nil;
    std::size_t instance_count_ = 0;
    bool lost_ = false;
    std::string error_;

    std::string name() const override { return std::string("Metal ray queries / ") + device.name.UTF8String; }
    const std::string& error() const override { return error_; }

    bool fail(const char* what, NSError* cause = nil) {
        error_ = what;
        if (cause) error_ += std::string(": ") + cause.localizedDescription.UTF8String;
        return false;
    }

    // A shared buffer of at least `bytes`, kept while it is large enough.
    bool reserve(id<MTLBuffer> __strong& buffer, std::size_t bytes,
                 MTLResourceOptions options = MTLResourceStorageModeShared) {
        const NSUInteger wanted = std::max<std::size_t>(bytes, 64);
        if (buffer && buffer.length >= wanted) return true;
        buffer = [device newBufferWithLength:std::max<NSUInteger>(wanted, buffer.length * 3 / 2)
                                     options:options];
        return buffer ? true : fail("Out of GPU memory for a ray buffer");
    }

    bool finish(id<MTLCommandBuffer> command) {
        dispatch_semaphore_t done = dispatch_semaphore_create(0);
        [command addCompletedHandler:^(id<MTLCommandBuffer>) {
          dispatch_semaphore_signal(done);
        }];
        [command commit];
        if (dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, kTimeout)) != 0) {
            lost_ = true;
            return fail("The GPU did not finish a ray submission in time");
        }
        if (command.status != MTLCommandBufferStatusCompleted) {
            return fail("A ray submission failed", command.error);
        }
        return true;
    }

    bool set_mesh(std::uint32_t id, const render::RayMeshData& data) override {
        if (lost_) return false;
        if (data.positions.empty() || data.indices.size() < 3) return fail("Empty ray mesh");
        @autoreleasepool {
            Mesh& mesh = meshes[id];
            mesh.changed = mesh.blas != nil;
            if (!reserve(mesh.vertices, data.positions.size_bytes()) ||
                !reserve(mesh.indices, data.indices.size_bytes())) {
                return false;
            }
            std::memcpy(mesh.vertices.contents, data.positions.data(), data.positions.size_bytes());
            std::memcpy(mesh.indices.contents, data.indices.data(), data.indices.size_bytes());
            mesh.triangles = data.indices.size() / 3;
            mesh.opaque = data.opaque;
            mesh.dirty = true;
            pending.insert(id);
            return true;
        }
    }

    void remove_mesh(std::uint32_t id) override {
        meshes.erase(id);
        pending.erase(id);
    }

    bool set_alpha(std::span<const render::RayFace> faces, std::span<const std::uint32_t> masks) override {
        if (lost_) return false;
        if (!reserve(faces_, faces.size_bytes()) || !reserve(masks_, masks.size_bytes())) return false;
        if (!faces.empty()) std::memcpy(faces_.contents, faces.data(), faces.size_bytes());
        if (!masks.empty()) std::memcpy(masks_.contents, masks.data(), masks.size_bytes());
        return true;
    }

    MTLPrimitiveAccelerationStructureDescriptor* describe(const Mesh& mesh) {
        auto geometry = [MTLAccelerationStructureTriangleGeometryDescriptor descriptor];
        geometry.vertexBuffer = mesh.vertices;
        geometry.vertexStride = sizeof(Vec3);
        geometry.indexBuffer = mesh.indices;
        geometry.indexType = MTLIndexTypeUInt32;
        geometry.triangleCount = mesh.triangles;
        geometry.opaque = mesh.opaque ? YES : NO;
        auto descriptor = [MTLPrimitiveAccelerationStructureDescriptor descriptor];
        descriptor.geometryDescriptors = @[ geometry ];
        // A mesh that is replaced is animated and rebuilt often.
        if (mesh.changed) descriptor.usage = MTLAccelerationStructureUsagePreferFastBuild;
        return descriptor;
    }

    bool encode(id<MTLCommandBuffer> command, id<MTLAccelerationStructure> __strong& target,
                MTLAccelerationStructureDescriptor* descriptor) {
        const auto sizes = [device accelerationStructureSizesWithDescriptor:descriptor];
        if (!target || target.size < sizes.accelerationStructureSize) {
            target = [device newAccelerationStructureWithSize:sizes.accelerationStructureSize];
        }
        if (!target || !reserve(scratch_, sizes.buildScratchBufferSize, MTLResourceStorageModePrivate)) {
            return fail("Out of GPU memory for an acceleration structure");
        }
        // One encoder per build: Metal then orders the reuse of the scratch buffer.
        auto encoder = [command accelerationStructureCommandEncoder];
        if (!encoder) return fail("No acceleration structure encoder");
        [encoder buildAccelerationStructure:target
                                 descriptor:descriptor
                              scratchBuffer:scratch_
                        scratchBufferOffset:0];
        [encoder endEncoding];
        return true;
    }

    bool build_pending() {
        id<MTLCommandBuffer> command = nil;
        std::size_t triangles = 0;
        for (const std::uint32_t id : pending) {
            Mesh& mesh = meshes[id];
            if (!command) command = [queue commandBuffer];
            if (!encode(command, mesh.blas, describe(mesh))) return false;
            mesh.dirty = false;
            triangles += mesh.triangles;
            if (triangles >= kBuildChunk) {
                if (!finish(command)) return false;
                command = nil;
                triangles = 0;
            }
        }
        pending.clear();
        return !command || finish(command);
    }

    bool set_scene(std::span<const render::RayInstance> scene) override {
        if (lost_) return false;
        @autoreleasepool {
            instance_count_ = 0;
            if (!build_pending()) return false;
            if (scene.empty()) return true;
            if (!reserve(instances_, scene.size() * sizeof(MTLAccelerationStructureInstanceDescriptor)) ||
                !reserve(face_offsets_, scene.size() * sizeof(std::uint32_t))) {
                return false;
            }
            auto* out = static_cast<MTLAccelerationStructureInstanceDescriptor*>(instances_.contents);
            auto* offsets = static_cast<std::uint32_t*>(face_offsets_.contents);
            blases_ = [NSMutableArray array];
            std::unordered_map<std::uint32_t, std::uint32_t> index;
            for (std::size_t i = 0; i < scene.size(); ++i) {
                const render::RayInstance& instance = scene[i];
                const auto mesh = meshes.find(instance.mesh);
                if (mesh == meshes.end() || !mesh->second.blas) return fail("Unknown ray mesh");
                const auto [entry, fresh] =
                    index.try_emplace(instance.mesh, static_cast<std::uint32_t>(blases_.count));
                if (fresh) [blases_ addObject:mesh->second.blas];
                MTLAccelerationStructureInstanceDescriptor descriptor{};
                for (int c = 0; c < 4; ++c) {
                    for (int r = 0; r < 3; ++r) {
                        descriptor.transformationMatrix.columns[c].elements[r] = instance.rows[r][c];
                    }
                }
                descriptor.mask = instance.mask;
                descriptor.accelerationStructureIndex = entry->second;
                out[i] = descriptor;
                offsets[i] = instance.face_offset;
            }
            auto descriptor = [MTLInstanceAccelerationStructureDescriptor descriptor];
            descriptor.instancedAccelerationStructures = blases_;
            descriptor.instanceCount = scene.size();
            descriptor.instanceDescriptorBuffer = instances_;
            auto command = [queue commandBuffer];
            if (!encode(command, top_, descriptor) || !finish(command)) return false;
            instance_count_ = scene.size();
            return true;
        }
    }

    bool trace(std::span<const render::Ray> rays, Vec3 sun, std::span<render::RayHit> hits) override {
        if (lost_) return false;
        if (rays.size() != hits.size()) return fail("Ray and hit counts differ");
        if (!instance_count_) {
            std::fill(hits.begin(), hits.end(), render::RayHit{});
            return true;
        }
        @autoreleasepool {
            if (!reserve(rays_, kChunk * sizeof(render::Ray)) ||
                !reserve(hits_, kChunk * sizeof(render::RayHit)) || !reserve(sun_, 16) ||
                !reserve(faces_, 0) || !reserve(masks_, 0)) {
                return false;
            }
            std::vector<__unsafe_unretained id<MTLResource>> used;
            used.reserve(blases_.count);
            for (id<MTLAccelerationStructure> blas in blases_) used.push_back(blas);
            for (std::size_t first = 0; first < rays.size(); first += kChunk) {
                const std::size_t count = std::min(kChunk, rays.size() - first);
                std::memcpy(rays_.contents, rays.data() + first, count * sizeof(render::Ray));
                const float constants[4] = {sun.x, sun.y, sun.z, static_cast<float>(count)};
                std::memcpy(sun_.contents, constants, sizeof(constants));
                auto command = [queue commandBuffer];
                auto pass = [command computeCommandEncoder];
                if (!pass) return fail("No compute encoder");
                [pass setComputePipelineState:pipeline];
                [pass useResources:used.data() count:used.size() usage:MTLResourceUsageRead];
                [pass setAccelerationStructure:top_ atBufferIndex:OE_RAY_BINDING_SCENE];
                [pass setBuffer:rays_ offset:0 atIndex:OE_RAY_BINDING_RAYS];
                [pass setBuffer:hits_ offset:0 atIndex:OE_RAY_BINDING_HITS];
                [pass setBuffer:face_offsets_ offset:0 atIndex:OE_RAY_BINDING_INSTANCES];
                [pass setBuffer:faces_ offset:0 atIndex:OE_RAY_BINDING_FACES];
                [pass setBuffer:masks_ offset:0 atIndex:OE_RAY_BINDING_MASKS];
                [pass setBuffer:sun_ offset:0 atIndex:OE_RAY_BINDING_SUN];
                [pass dispatchThreadgroups:MTLSizeMake((count + OE_RAY_GROUP - 1) / OE_RAY_GROUP, 1, 1)
                     threadsPerThreadgroup:MTLSizeMake(OE_RAY_GROUP, 1, 1)];
                [pass endEncoding];
                if (!finish(command)) return false;
                std::memcpy(hits.data() + first, hits_.contents, count * sizeof(render::RayHit));
            }
            return true;
        }
    }
};

} // namespace

std::unique_ptr<render::RayBackend> make_ray_device(std::string_view adapter, std::string& reason) {
    @autoreleasepool {
        auto rays = std::make_unique<MetalRays>();
        // The GPU that draws, where its name is known.
        for (id<MTLDevice> device in MTLCopyAllDevices()) {
            if (adapter == device.name.UTF8String) rays->device = device;
        }
        if (!rays->device) rays->device = MTLCreateSystemDefaultDevice();
        if (!rays->device || !rays->device.supportsRaytracing) {
            reason = "This GPU has no Metal ray tracing";
            return {};
        }
        NSError* error = nil;
        auto source = [NSString stringWithUTF8String:shaders::kTriangleQueryMsl];
        auto library = [rays->device newLibraryWithSource:source options:nil error:&error];
        auto function = [library newFunctionWithName:@"main0"];
        if (function) rays->pipeline = [rays->device newComputePipelineStateWithFunction:function error:&error];
        rays->queue = [rays->device newCommandQueue];
        if (!rays->pipeline || !rays->queue) {
            reason = "Metal ray query pipeline unavailable";
            if (error) reason += std::string(": ") + error.localizedDescription.UTF8String;
            return {};
        }
        return rays;
    }
}

} // namespace oe::drivers
