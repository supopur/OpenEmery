// The Vulkan 1.2 ray backend (KHR ray queries) on a device of its own: SDL_GPU exposes neither
// acceleration structures nor its VkDevice. Memory is taken in large blocks (drivers allow only
// a few thousand allocations), mesh structures are kept, and every submission is waited for with
// a time limit, so nothing is written or freed while the GPU may still use it.
#include "oe/drivers/ray_device.hpp"

#include "oe/render/ray_shared.h"
#include "shaders.generated.hpp"

#include <SDL3/SDL_loadso.h>
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>

#include <algorithm>
#include <bit>
#include <cstring>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace oe::drivers {
namespace {
#define OE_INSTANCE_FUNCS(X) \
    X(DestroyInstance) X(EnumeratePhysicalDevices) X(GetPhysicalDeviceProperties2) \
    X(GetPhysicalDeviceMemoryProperties) X(GetPhysicalDeviceFeatures2) \
    X(GetPhysicalDeviceQueueFamilyProperties) X(EnumerateDeviceExtensionProperties) \
    X(CreateDevice) X(GetDeviceProcAddr)
#define OE_DEVICE_FUNCS(X) \
    X(DestroyDevice) X(GetDeviceQueue) X(CreateBuffer) X(GetBufferMemoryRequirements) \
    X(AllocateMemory) X(BindBufferMemory) X(GetBufferDeviceAddress) X(MapMemory) \
    X(InvalidateMappedMemoryRanges) X(DestroyBuffer) X(FreeMemory) X(CreateCommandPool) \
    X(DestroyCommandPool) X(AllocateCommandBuffers) X(ResetCommandPool) X(BeginCommandBuffer) \
    X(EndCommandBuffer) X(QueueSubmit) X(CreateFence) X(DestroyFence) X(ResetFences) X(WaitForFences) \
    X(CreateDescriptorSetLayout) X(CreateDescriptorPool) X(AllocateDescriptorSets) X(UpdateDescriptorSets) \
    X(DestroyDescriptorSetLayout) X(DestroyDescriptorPool) X(CreatePipelineLayout) X(CreateShaderModule) \
    X(CreateComputePipelines) X(DestroyPipelineLayout) X(DestroyPipeline) X(DestroyShaderModule) \
    X(GetAccelerationStructureBuildSizesKHR) X(CreateAccelerationStructureKHR) \
    X(GetAccelerationStructureDeviceAddressKHR) X(DestroyAccelerationStructureKHR) \
    X(CmdBuildAccelerationStructuresKHR) X(CmdPipelineBarrier) X(CmdBindPipeline) \
    X(CmdBindDescriptorSets) X(CmdDispatch)

constexpr std::size_t kChunk = 65536;              // rays of one submission
constexpr std::size_t kBuildChunk = 250000;        // triangles of one build submission
constexpr std::uint64_t kTimeout = 5000000000;     // ns
constexpr VkDeviceSize kBlock = 64 * 1024 * 1024;  // of memory
constexpr VkDeviceSize kMinAlignment = 256;

static_assert(sizeof(render::Ray) == 32 && sizeof(render::RayHit) == 8 && sizeof(render::RayFace) == 32);
static_assert(sizeof(Vec3) == 12);

template <class T> T info(VkStructureType type) {
    T value{};
    value.sType = type;
    return value;
}

enum class Memory : std::uint8_t { Device, Upload, Readback };

struct Block {
    VkDeviceMemory memory{};
    VkDeviceSize size = 0;
    std::uint32_t type = 0;
    std::uint8_t* mapped = nullptr;
    std::vector<std::pair<VkDeviceSize, VkDeviceSize>> free; // offset, size; sorted
};

struct Buffer {
    VkBuffer handle{};
    std::size_t block = 0;
    VkDeviceSize offset = 0, reserved = 0, size = 0;
    VkDeviceAddress address = 0;
    std::uint8_t* mapped = nullptr;
};

struct Accel {
    Buffer buffer;
    VkAccelerationStructureKHR handle{};
    VkDeviceAddress address = 0;
};

struct Mesh {
    Buffer vertices, indices;
    Accel blas;
    std::uint32_t vertex_count = 0, triangles = 0;
    bool opaque = true, changed = false;
};

class VulkanRays final : public render::RayBackend {
    SDL_SharedObject* loader = nullptr;
    VkInstance instance{};
    VkDevice device{};
    VkQueue queue{};
    VkPhysicalDeviceMemoryProperties memory{};
    VkCommandPool commands{};
    VkCommandBuffer cmd{};
    VkFence fence{};
    VkDescriptorSetLayout bindings{};
    VkDescriptorPool pool{};
    VkDescriptorSet set{};
    VkPipelineLayout layout{};
    VkPipeline pipeline{};
    VkShaderModule shader{};
    std::string label, error_;
    VkDeviceSize alignment = 1;
    std::uint32_t family = 0;
    bool lost_ = false;

    std::vector<Block> blocks;
    std::unordered_map<std::uint32_t, Mesh> meshes;
    std::unordered_set<std::uint32_t> pending;
    Buffer scratch, instances, face_offsets, faces, masks, sun_buffer, rays_buffer, hits_buffer;
    Accel top;
    std::size_t instance_count = 0;

#define OE_DECLARE(f) PFN_vk##f f = nullptr;
    OE_INSTANCE_FUNCS(OE_DECLARE)
    OE_DEVICE_FUNCS(OE_DECLARE)
#undef OE_DECLARE

    bool fail(const std::string& what, VkResult result = VK_SUCCESS) {
        error_ = what;
        if (result != VK_SUCCESS) error_ += " (VkResult " + std::to_string(static_cast<int>(result)) + ")";
        return false;
    }

    // ---- memory ----

    bool memory_type(std::uint32_t bits, VkMemoryPropertyFlags flags, std::uint32_t& type) const {
        for (type = 0; type < memory.memoryTypeCount; ++type) {
            if ((bits & (1u << type)) && (memory.memoryTypes[type].propertyFlags & flags) == flags) return true;
        }
        return false;
    }

    bool pick_type(std::uint32_t bits, Memory kind, std::uint32_t& type) const {
        constexpr VkMemoryPropertyFlags kVisible = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
        constexpr VkMemoryPropertyFlags kCoherent = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        switch (kind) {
        case Memory::Device:
            return memory_type(bits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, type);
        case Memory::Upload:
            return memory_type(bits, kVisible | kCoherent, type);
        case Memory::Readback:
            // Reading uncached memory with the CPU is very slow.
            return memory_type(bits, kVisible | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, type) ||
                   memory_type(bits, kVisible | kCoherent, type);
        }
        return false;
    }

    static bool take(Block& block, VkDeviceSize size, VkDeviceSize align, VkDeviceSize& offset) {
        for (std::size_t i = 0; i < block.free.size(); ++i) {
            const auto [start, length] = block.free[i];
            const VkDeviceSize at = (start + align - 1) / align * align;
            if (at + size > start + length) continue;
            const VkDeviceSize end = start + length;
            block.free.erase(block.free.begin() + static_cast<std::ptrdiff_t>(i));
            auto next = block.free.begin() + static_cast<std::ptrdiff_t>(i);
            if (at + size < end) next = block.free.insert(next, {at + size, end - at - size});
            if (at > start) block.free.insert(next, {start, at - start});
            offset = at;
            return true;
        }
        return false;
    }

    static void give(Block& block, VkDeviceSize offset, VkDeviceSize size) {
        auto at = std::lower_bound(block.free.begin(), block.free.end(), std::pair{offset, VkDeviceSize{0}});
        at = block.free.insert(at, {offset, size});
        if (at + 1 != block.free.end() && at->first + at->second == (at + 1)->first) {
            at->second += (at + 1)->second;
            block.free.erase(at + 1);
        }
        if (at != block.free.begin() && (at - 1)->first + (at - 1)->second == at->first) {
            (at - 1)->second += at->second;
            block.free.erase(at);
        }
    }

    void destroy(Buffer& b) {
        if (b.handle) {
            DestroyBuffer(device, b.handle, nullptr);
            give(blocks[b.block], b.offset, b.reserved);
        }
        b = {};
    }

    void destroy(Accel& a) {
        if (a.handle) DestroyAccelerationStructureKHR(device, a.handle, nullptr);
        a.handle = {};
        a.address = 0;
        destroy(a.buffer);
    }

    void destroy(Mesh& m) {
        destroy(m.blas);
        destroy(m.vertices);
        destroy(m.indices);
    }

    // A buffer of at least `bytes`, kept while it is large enough. Its contents are lost when
    // it is replaced.
    bool reserve(Buffer& b, VkDeviceSize bytes, VkBufferUsageFlags usage, Memory kind) {
        bytes = std::max<VkDeviceSize>(bytes, 64);
        if (b.handle && b.size >= bytes) return true;
        const VkDeviceSize size = std::max(bytes, b.size + b.size / 2);
        destroy(b);
        auto ci = info<VkBufferCreateInfo>(VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO);
        ci.size = size;
        ci.usage = usage | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
        VkBuffer handle{};
        if (const VkResult r = CreateBuffer(device, &ci, nullptr, &handle)) return fail("vkCreateBuffer", r);
        VkMemoryRequirements req{};
        GetBufferMemoryRequirements(device, handle, &req);
        std::uint32_t type = 0;
        if (!pick_type(req.memoryTypeBits, kind, type)) {
            DestroyBuffer(device, handle, nullptr);
            return fail("No suitable ray memory type");
        }
        const VkDeviceSize align = std::max(req.alignment, kMinAlignment);
        std::size_t block = 0;
        VkDeviceSize offset = 0;
        while (block < blocks.size() && (blocks[block].type != type || !take(blocks[block], req.size, align, offset))) {
            ++block;
        }
        if (block == blocks.size()) {
            Block fresh;
            fresh.size = std::max(kBlock, req.size);
            fresh.type = type;
            auto extra = info<VkMemoryAllocateFlagsInfo>(VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO);
            extra.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
            auto alloc = info<VkMemoryAllocateInfo>(VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO);
            alloc.pNext = &extra;
            alloc.allocationSize = fresh.size;
            alloc.memoryTypeIndex = type;
            VkResult r = AllocateMemory(device, &alloc, nullptr, &fresh.memory);
            if (r == VK_SUCCESS &&
                (memory.memoryTypes[type].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)) {
                void* mapped = nullptr;
                r = MapMemory(device, fresh.memory, 0, VK_WHOLE_SIZE, 0, &mapped);
                fresh.mapped = static_cast<std::uint8_t*>(mapped);
            }
            if (r != VK_SUCCESS) {
                if (fresh.memory) FreeMemory(device, fresh.memory, nullptr);
                DestroyBuffer(device, handle, nullptr);
                return fail("Out of GPU memory for ray tracing", r);
            }
            fresh.free = {{0, fresh.size}};
            take(fresh, req.size, align, offset);
            blocks.push_back(std::move(fresh));
        }
        b.handle = handle;
        b.block = block;
        b.offset = offset;
        b.reserved = req.size;
        b.size = size;
        b.mapped = blocks[block].mapped ? blocks[block].mapped + offset : nullptr;
        if (const VkResult r = BindBufferMemory(device, handle, blocks[block].memory, offset)) {
            destroy(b);
            return fail("vkBindBufferMemory", r);
        }
        auto address = info<VkBufferDeviceAddressInfo>(VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO);
        address.buffer = handle;
        b.address = GetBufferDeviceAddress(device, &address);
        return true;
    }

    // ---- submission ----

    bool begin() {
        if (const VkResult r = ResetCommandPool(device, commands, 0)) return fail("vkResetCommandPool", r);
        auto info_ = info<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
        info_.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (const VkResult r = BeginCommandBuffer(cmd, &info_)) return fail("vkBeginCommandBuffer", r);
        return true;
    }

    bool submit() {
        if (const VkResult r = EndCommandBuffer(cmd)) return fail("vkEndCommandBuffer", r);
        if (const VkResult r = ResetFences(device, 1, &fence)) return fail("vkResetFences", r);
        auto s = info<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
        s.commandBufferCount = 1;
        s.pCommandBuffers = &cmd;
        if (const VkResult r = QueueSubmit(queue, 1, &s, fence)) {
            lost_ = r == VK_ERROR_DEVICE_LOST;
            return fail("vkQueueSubmit", r);
        }
        if (const VkResult r = WaitForFences(device, 1, &fence, VK_TRUE, kTimeout)) {
            lost_ = true; // the work may still run: nothing of this device is touched again
            return fail("The GPU did not finish a ray submission in time", r);
        }
        return true;
    }

    // ---- acceleration structures ----

    // Sizes a structure and makes (or keeps) its storage; `build` gets the scratch size.
    bool prepare(Accel& target, VkAccelerationStructureBuildGeometryInfoKHR& build, std::uint32_t count,
                 VkDeviceSize& scratch_size) {
        auto sizes = info<VkAccelerationStructureBuildSizesInfoKHR>(
            VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR);
        GetAccelerationStructureBuildSizesKHR(device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &build,
                                              &count, &sizes);
        scratch_size = sizes.buildScratchSize + alignment;
        if (!target.handle || target.buffer.size < sizes.accelerationStructureSize) {
            if (target.handle) DestroyAccelerationStructureKHR(device, target.handle, nullptr);
            target.handle = {};
            if (!reserve(target.buffer, sizes.accelerationStructureSize,
                         VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR, Memory::Device)) {
                return false;
            }
            auto ci = info<VkAccelerationStructureCreateInfoKHR>(
                VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR);
            ci.buffer = target.buffer.handle;
            ci.size = target.buffer.size;
            ci.type = build.type;
            if (const VkResult r = CreateAccelerationStructureKHR(device, &ci, nullptr, &target.handle)) {
                return fail("vkCreateAccelerationStructureKHR", r);
            }
            auto address = info<VkAccelerationStructureDeviceAddressInfoKHR>(
                VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR);
            address.accelerationStructure = target.handle;
            target.address = GetAccelerationStructureDeviceAddressKHR(device, &address);
        }
        build.dstAccelerationStructure = target.handle;
        return true;
    }

    void record(VkAccelerationStructureBuildGeometryInfoKHR& build, std::uint32_t count) {
        build.scratchData.deviceAddress = (scratch.address + alignment - 1) / alignment * alignment;
        VkAccelerationStructureBuildRangeInfoKHR range{count, 0, 0, 0};
        const VkAccelerationStructureBuildRangeInfoKHR* ranges = &range;
        CmdBuildAccelerationStructuresKHR(cmd, 1, &build, &ranges);
        // The next build reuses the scratch buffer; the top level and the queries read.
        auto barrier = info<VkMemoryBarrier>(VK_STRUCTURE_TYPE_MEMORY_BARRIER);
        barrier.srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
        barrier.dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR |
                                VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
        CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                           VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR |
                               VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                           0, 1, &barrier, 0, nullptr, 0, nullptr);
    }

    static VkAccelerationStructureGeometryKHR triangles_of(const Mesh& mesh) {
        auto g = info<VkAccelerationStructureGeometryKHR>(VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR);
        g.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
        g.flags = mesh.opaque ? VkGeometryFlagsKHR{VK_GEOMETRY_OPAQUE_BIT_KHR}
                              : VkGeometryFlagsKHR{VK_GEOMETRY_NO_DUPLICATE_ANY_HIT_INVOCATION_BIT_KHR};
        auto& t = g.geometry.triangles;
        t.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
        t.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
        t.vertexData.deviceAddress = mesh.vertices.address;
        t.vertexStride = sizeof(Vec3);
        t.maxVertex = mesh.vertex_count - 1;
        t.indexType = VK_INDEX_TYPE_UINT32;
        t.indexData.deviceAddress = mesh.indices.address;
        return g;
    }

    static VkAccelerationStructureBuildGeometryInfoKHR
    build_info(const VkAccelerationStructureGeometryKHR& geometry, VkAccelerationStructureTypeKHR type,
               VkBuildAccelerationStructureFlagBitsKHR flag) {
        auto b = info<VkAccelerationStructureBuildGeometryInfoKHR>(
            VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR);
        b.type = type;
        b.flags = static_cast<VkBuildAccelerationStructureFlagsKHR>(flag);
        b.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
        b.geometryCount = 1;
        b.pGeometries = &geometry;
        return b;
    }

    bool build_pending() {
        if (pending.empty()) return true;
        // Every structure and the one scratch buffer first: nothing moves while recording.
        struct Job {
            Mesh* mesh;
            VkAccelerationStructureGeometryKHR geometry;
            VkAccelerationStructureBuildGeometryInfoKHR build;
        };
        std::vector<Job> jobs;
        jobs.reserve(pending.size());
        VkDeviceSize largest = 0;
        for (const std::uint32_t id : pending) {
            Mesh& mesh = meshes[id];
            jobs.push_back({&mesh, triangles_of(mesh), {}});
            Job& job = jobs.back();
            job.build = build_info(job.geometry, VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR,
                                   mesh.changed ? VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR
                                                : VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR);
            VkDeviceSize size = 0;
            if (!prepare(mesh.blas, job.build, mesh.triangles, size)) return false;
            largest = std::max(largest, size);
        }
        if (!reserve(scratch, largest, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, Memory::Device) || !begin()) {
            return false;
        }
        std::size_t recorded = 0;
        for (std::size_t i = 0; i < jobs.size(); ++i) {
            record(jobs[i].build, jobs[i].mesh->triangles);
            recorded += jobs[i].mesh->triangles;
            if (recorded >= kBuildChunk && i + 1 < jobs.size()) {
                if (!submit() || !begin()) return false;
                recorded = 0;
            }
        }
        if (!submit()) return false;
        pending.clear();
        return true;
    }

    // ---- device ----

    struct Candidate {
        VkPhysicalDevice device{};
        std::uint32_t family = 0;
        int score = 0;
    };

    bool usable(VkPhysicalDevice physical, std::string_view adapter, Candidate& out) const {
        auto props = info<VkPhysicalDeviceProperties2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2);
        GetPhysicalDeviceProperties2(physical, &props);
        const auto& p = props.properties;
        if (p.apiVersion < VK_API_VERSION_1_2 || p.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU) return false;
        std::uint32_t n = 0;
        if (EnumerateDeviceExtensionProperties(physical, nullptr, &n, nullptr) != VK_SUCCESS) return false;
        std::vector<VkExtensionProperties> extensions(n);
        if (EnumerateDeviceExtensionProperties(physical, nullptr, &n, extensions.data()) != VK_SUCCESS) {
            return false;
        }
        for (const char* wanted : kExtensions) {
            if (std::none_of(extensions.begin(), extensions.end(), [&](const VkExtensionProperties& e) {
                    return std::strcmp(e.extensionName, wanted) == 0;
                })) {
                return false;
            }
        }
        auto query = info<VkPhysicalDeviceRayQueryFeaturesKHR>(
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR);
        auto accel = info<VkPhysicalDeviceAccelerationStructureFeaturesKHR>(
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR);
        auto address = info<VkPhysicalDeviceBufferDeviceAddressFeatures>(
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES);
        auto features = info<VkPhysicalDeviceFeatures2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2);
        features.pNext = &query;
        query.pNext = &accel;
        accel.pNext = &address;
        GetPhysicalDeviceFeatures2(physical, &features);
        if (!query.rayQuery || !accel.accelerationStructure || !address.bufferDeviceAddress) return false;
        GetPhysicalDeviceQueueFamilyProperties(physical, &n, nullptr);
        std::vector<VkQueueFamilyProperties> families(n);
        GetPhysicalDeviceQueueFamilyProperties(physical, &n, families.data());
        std::uint32_t chosen = n;
        for (std::uint32_t i = 0; i < n; ++i) {
            if (!(families[i].queueFlags & VK_QUEUE_COMPUTE_BIT)) continue;
            // A compute queue without graphics runs beside the drawing.
            if (chosen == n || !(families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)) chosen = i;
        }
        if (chosen == n) return false;
        out.device = physical;
        out.family = chosen;
        out.score = p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU     ? 3
                    : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 2
                                                                             : 1;
        if (adapter == p.deviceName) out.score += 10;
        return true;
    }

    bool open(const Candidate& candidate) {
        auto limits = info<VkPhysicalDeviceAccelerationStructurePropertiesKHR>(
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR);
        auto props = info<VkPhysicalDeviceProperties2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2);
        props.pNext = &limits;
        GetPhysicalDeviceProperties2(candidate.device, &props);
        auto query = info<VkPhysicalDeviceRayQueryFeaturesKHR>(
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR);
        auto accel = info<VkPhysicalDeviceAccelerationStructureFeaturesKHR>(
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR);
        auto address = info<VkPhysicalDeviceBufferDeviceAddressFeatures>(
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES);
        query.rayQuery = accel.accelerationStructure = address.bufferDeviceAddress = VK_TRUE;
        query.pNext = &accel;
        accel.pNext = &address;
        const float priority = 0.5f;
        auto q = info<VkDeviceQueueCreateInfo>(VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO);
        q.queueFamilyIndex = candidate.family;
        q.queueCount = 1;
        q.pQueuePriorities = &priority;
        auto ci = info<VkDeviceCreateInfo>(VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO);
        ci.pNext = &query;
        ci.queueCreateInfoCount = 1;
        ci.pQueueCreateInfos = &q;
        ci.enabledExtensionCount = static_cast<std::uint32_t>(std::size(kExtensions));
        ci.ppEnabledExtensionNames = kExtensions;
        if (const VkResult r = CreateDevice(candidate.device, &ci, nullptr, &device)) {
            return fail("vkCreateDevice", r);
        }
        label = std::string("Vulkan ray queries / ") + props.properties.deviceName;
        alignment = std::max<VkDeviceSize>(limits.minAccelerationStructureScratchOffsetAlignment, 1);
        family = candidate.family;
        GetPhysicalDeviceMemoryProperties(candidate.device, &memory);
        return true;
    }

    bool setup() {
        GetDeviceQueue(device, family, 0, &queue);
        auto cp = info<VkCommandPoolCreateInfo>(VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO);
        cp.queueFamilyIndex = family;
        VkResult r = CreateCommandPool(device, &cp, nullptr, &commands);
        if (r) return fail("vkCreateCommandPool", r);
        auto ca = info<VkCommandBufferAllocateInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO);
        ca.commandPool = commands;
        ca.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ca.commandBufferCount = 1;
        if ((r = AllocateCommandBuffers(device, &ca, &cmd))) return fail("vkAllocateCommandBuffers", r);
        auto fc = info<VkFenceCreateInfo>(VK_STRUCTURE_TYPE_FENCE_CREATE_INFO);
        if ((r = CreateFence(device, &fc, nullptr, &fence))) return fail("vkCreateFence", r);
        VkDescriptorSetLayoutBinding slots[OE_RAY_BINDINGS]{};
        for (std::uint32_t i = 0; i < OE_RAY_BINDINGS; ++i) {
            slots[i] = {i,
                        i == OE_RAY_BINDING_SCENE ? VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR
                                                  : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                        1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        }
        auto sl = info<VkDescriptorSetLayoutCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO);
        sl.bindingCount = OE_RAY_BINDINGS;
        sl.pBindings = slots;
        if ((r = CreateDescriptorSetLayout(device, &sl, nullptr, &bindings))) {
            return fail("vkCreateDescriptorSetLayout", r);
        }
        const VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1},
                                              {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, OE_RAY_BINDINGS - 1}};
        auto dp = info<VkDescriptorPoolCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO);
        dp.maxSets = 1;
        dp.poolSizeCount = 2;
        dp.pPoolSizes = sizes;
        if ((r = CreateDescriptorPool(device, &dp, nullptr, &pool))) return fail("vkCreateDescriptorPool", r);
        auto ds = info<VkDescriptorSetAllocateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO);
        ds.descriptorPool = pool;
        ds.descriptorSetCount = 1;
        ds.pSetLayouts = &bindings;
        if ((r = AllocateDescriptorSets(device, &ds, &set))) return fail("vkAllocateDescriptorSets", r);
        auto pl = info<VkPipelineLayoutCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO);
        pl.setLayoutCount = 1;
        pl.pSetLayouts = &bindings;
        if ((r = CreatePipelineLayout(device, &pl, nullptr, &layout))) return fail("vkCreatePipelineLayout", r);
        auto sm = info<VkShaderModuleCreateInfo>(VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO);
        sm.codeSize = sizeof(shaders::kTriangleQuerySpirv);
        std::vector<std::uint32_t> words(sm.codeSize / 4);
        std::memcpy(words.data(), shaders::kTriangleQuerySpirv, sm.codeSize);
        sm.pCode = words.data();
        if ((r = CreateShaderModule(device, &sm, nullptr, &shader))) return fail("vkCreateShaderModule", r);
        auto pipe = info<VkComputePipelineCreateInfo>(VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO);
        pipe.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        pipe.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        pipe.stage.module = shader;
        pipe.stage.pName = "main";
        pipe.layout = layout;
        if ((r = CreateComputePipelines(device, VK_NULL_HANDLE, 1, &pipe, nullptr, &pipeline))) {
            return fail("vkCreateComputePipelines", r);
        }
        return true;
    }

    static constexpr const char* kExtensions[] = {VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME,
                                                  VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME,
                                                  VK_KHR_RAY_QUERY_EXTENSION_NAME};

  public:
    ~VulkanRays() override {
        // A device that did not finish its work is left alone: freeing what it uses is undefined.
        if (lost_) return;
        if (device && DestroyDevice) {
            if (DestroyBuffer) {
                for (auto& [id, mesh] : meshes) destroy(mesh);
                destroy(top);
                for (Buffer* b : {&scratch, &instances, &face_offsets, &faces, &masks, &sun_buffer, &rays_buffer,
                                  &hits_buffer}) {
                    destroy(*b);
                }
                for (const Block& block : blocks) FreeMemory(device, block.memory, nullptr);
                if (pipeline) DestroyPipeline(device, pipeline, nullptr);
                if (shader) DestroyShaderModule(device, shader, nullptr);
                if (layout) DestroyPipelineLayout(device, layout, nullptr);
                if (pool) DestroyDescriptorPool(device, pool, nullptr);
                if (bindings) DestroyDescriptorSetLayout(device, bindings, nullptr);
                if (fence) DestroyFence(device, fence, nullptr);
                if (commands) DestroyCommandPool(device, commands, nullptr);
            }
            DestroyDevice(device, nullptr);
        }
        if (instance && DestroyInstance) DestroyInstance(instance, nullptr);
        if (loader) SDL_UnloadObject(loader);
    }

    std::string name() const override { return label; }
    const std::string& error() const override { return error_; }

    bool init(std::string_view adapter) {
#ifdef _WIN32
        loader = SDL_LoadObject("vulkan-1.dll");
#else
        loader = SDL_LoadObject("libvulkan.so.1");
#endif
        if (!loader) return fail("No Vulkan loader");
        const auto get = std::bit_cast<PFN_vkGetInstanceProcAddr>(SDL_LoadFunction(loader, "vkGetInstanceProcAddr"));
        if (!get) return fail("No vkGetInstanceProcAddr");
        const auto create = std::bit_cast<PFN_vkCreateInstance>(get(nullptr, "vkCreateInstance"));
        auto app = info<VkApplicationInfo>(VK_STRUCTURE_TYPE_APPLICATION_INFO);
        app.apiVersion = VK_API_VERSION_1_2;
        auto ci = info<VkInstanceCreateInfo>(VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO);
        ci.pApplicationInfo = &app;
        if (!create) return fail("No vkCreateInstance");
        if (const VkResult r = create(&ci, nullptr, &instance)) return fail("vkCreateInstance", r);
#define OE_LOAD(f) \
    if (!(f = std::bit_cast<PFN_vk##f>(get(instance, "vk" #f)))) return fail("Missing vk" #f);
        OE_INSTANCE_FUNCS(OE_LOAD)
#undef OE_LOAD
        std::uint32_t count = 0;
        if (EnumeratePhysicalDevices(instance, &count, nullptr) || !count) return fail("No Vulkan GPU");
        std::vector<VkPhysicalDevice> devices(count);
        if (EnumeratePhysicalDevices(instance, &count, devices.data())) return fail("No Vulkan GPU");
        Candidate best;
        for (VkPhysicalDevice physical : devices) {
            Candidate c;
            if (usable(physical, adapter, c) && c.score > best.score) best = c;
        }
        if (!best.score) return fail("No GPU with Vulkan 1.2 and KHR ray queries");
        if (!open(best)) return false;
#define OE_LOAD(f) \
    if (!(f = std::bit_cast<PFN_vk##f>(GetDeviceProcAddr(device, "vk" #f)))) return fail("Missing vk" #f);
        OE_DEVICE_FUNCS(OE_LOAD)
#undef OE_LOAD
        return setup();
    }

    bool set_mesh(std::uint32_t id, const render::RayMeshData& data) override {
        if (lost_) return false;
        if (data.positions.empty() || data.indices.size() < 3) return fail("Empty ray mesh");
        Mesh& mesh = meshes[id];
        mesh.changed = mesh.blas.handle != VkAccelerationStructureKHR{};
        constexpr VkBufferUsageFlags kInput =
            VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
        if (!reserve(mesh.vertices, data.positions.size_bytes(), kInput, Memory::Upload) ||
            !reserve(mesh.indices, data.indices.size_bytes(), kInput, Memory::Upload)) {
            return false;
        }
        std::memcpy(mesh.vertices.mapped, data.positions.data(), data.positions.size_bytes());
        std::memcpy(mesh.indices.mapped, data.indices.data(), data.indices.size_bytes());
        mesh.vertex_count = static_cast<std::uint32_t>(data.positions.size());
        mesh.triangles = static_cast<std::uint32_t>(data.indices.size() / 3);
        mesh.opaque = data.opaque;
        pending.insert(id);
        return true;
    }

    void remove_mesh(std::uint32_t id) override {
        const auto it = meshes.find(id);
        if (it == meshes.end() || lost_) return;
        destroy(it->second);
        meshes.erase(it);
        pending.erase(id);
    }

    bool set_alpha(std::span<const render::RayFace> f, std::span<const std::uint32_t> m) override {
        if (lost_) return false;
        if (!reserve(faces, f.size_bytes(), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, Memory::Upload) ||
            !reserve(masks, m.size_bytes(), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, Memory::Upload)) {
            return false;
        }
        if (!f.empty()) std::memcpy(faces.mapped, f.data(), f.size_bytes());
        if (!m.empty()) std::memcpy(masks.mapped, m.data(), m.size_bytes());
        return true;
    }

    bool set_scene(std::span<const render::RayInstance> scene) override {
        if (lost_) return false;
        instance_count = 0;
        if (!build_pending()) return false;
        if (scene.empty()) return true;
        if (!reserve(instances, scene.size() * sizeof(VkAccelerationStructureInstanceKHR),
                     VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR, Memory::Upload) ||
            !reserve(face_offsets, scene.size() * sizeof(std::uint32_t), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                     Memory::Upload)) {
            return false;
        }
        for (std::size_t i = 0; i < scene.size(); ++i) {
            const render::RayInstance& in = scene[i];
            const auto mesh = meshes.find(in.mesh);
            if (mesh == meshes.end() || !mesh->second.blas.address) return fail("Unknown ray mesh");
            VkAccelerationStructureInstanceKHR out{};
            std::memcpy(&out.transform, in.rows, sizeof(out.transform));
            out.mask = in.mask & 0xffu;
            out.accelerationStructureReference = mesh->second.blas.address;
            std::memcpy(instances.mapped + i * sizeof(out), &out, sizeof(out));
            std::memcpy(face_offsets.mapped + i * sizeof(std::uint32_t), &in.face_offset, sizeof(std::uint32_t));
        }
        auto geometry = info<VkAccelerationStructureGeometryKHR>(
            VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR);
        geometry.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
        geometry.geometry.instances.sType =
            VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
        geometry.geometry.instances.data.deviceAddress = instances.address;
        auto build = build_info(geometry, VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR,
                                VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR);
        const auto count = static_cast<std::uint32_t>(scene.size());
        VkDeviceSize size = 0;
        if (!prepare(top, build, count, size) ||
            !reserve(scratch, size, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, Memory::Device) || !begin()) {
            return false;
        }
        record(build, count);
        if (!submit()) return false;
        instance_count = scene.size();
        return true;
    }

    bool trace(std::span<const render::Ray> rays, Vec3 sun, std::span<render::RayHit> hits) override {
        if (lost_) return false;
        if (rays.size() != hits.size()) return fail("Ray and hit counts differ");
        if (!instance_count) {
            std::fill(hits.begin(), hits.end(), render::RayHit{});
            return true;
        }
        constexpr VkBufferUsageFlags kStorage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        if (!reserve(rays_buffer, kChunk * sizeof(render::Ray), kStorage, Memory::Upload) ||
            !reserve(hits_buffer, kChunk * sizeof(render::RayHit), kStorage, Memory::Readback) ||
            !reserve(sun_buffer, 16, kStorage, Memory::Upload) ||
            !reserve(faces, 0, kStorage, Memory::Upload) || !reserve(masks, 0, kStorage, Memory::Upload)) {
            return false;
        }
        auto as = info<VkWriteDescriptorSetAccelerationStructureKHR>(
            VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR);
        as.accelerationStructureCount = 1;
        as.pAccelerationStructures = &top.handle;
        VkDescriptorBufferInfo buffers[OE_RAY_BINDINGS]{};
        const std::pair<std::uint32_t, const Buffer*> slots[] = {{OE_RAY_BINDING_RAYS, &rays_buffer},
                                                                 {OE_RAY_BINDING_HITS, &hits_buffer},
                                                                 {OE_RAY_BINDING_INSTANCES, &face_offsets},
                                                                 {OE_RAY_BINDING_FACES, &faces},
                                                                 {OE_RAY_BINDING_MASKS, &masks},
                                                                 {OE_RAY_BINDING_SUN, &sun_buffer}};
        VkWriteDescriptorSet writes[OE_RAY_BINDINGS]{};
        for (std::uint32_t i = 0; i < OE_RAY_BINDINGS; ++i) {
            writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[i].dstSet = set;
            writes[i].dstBinding = i;
            writes[i].descriptorCount = 1;
            writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        }
        writes[OE_RAY_BINDING_SCENE].descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
        writes[OE_RAY_BINDING_SCENE].pNext = &as;
        for (const auto& [binding, buffer] : slots) {
            buffers[binding] = {buffer->handle, 0, VK_WHOLE_SIZE};
            writes[binding].pBufferInfo = &buffers[binding];
        }
        UpdateDescriptorSets(device, OE_RAY_BINDINGS, writes, 0, nullptr);
        for (std::size_t first = 0; first < rays.size(); first += kChunk) {
            const std::size_t count = std::min(kChunk, rays.size() - first);
            std::memcpy(rays_buffer.mapped, rays.data() + first, count * sizeof(render::Ray));
            const float constants[4] = {sun.x, sun.y, sun.z, static_cast<float>(count)};
            std::memcpy(sun_buffer.mapped, constants, sizeof(constants));
            if (!begin()) return false;
            CmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
            CmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, nullptr);
            CmdDispatch(cmd, static_cast<std::uint32_t>((count + OE_RAY_GROUP - 1) / OE_RAY_GROUP), 1, 1);
            auto barrier = info<VkMemoryBarrier>(VK_STRUCTURE_TYPE_MEMORY_BARRIER);
            barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
            CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1,
                               &barrier, 0, nullptr, 0, nullptr);
            if (!submit()) return false;
            const Block& block = blocks[hits_buffer.block];
            if (!(memory.memoryTypes[block.type].propertyFlags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) {
                auto range = info<VkMappedMemoryRange>(VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE);
                range.memory = block.memory;
                range.size = VK_WHOLE_SIZE;
                if (const VkResult r = InvalidateMappedMemoryRanges(device, 1, &range)) {
                    return fail("vkInvalidateMappedMemoryRanges", r);
                }
            }
            std::memcpy(hits.data() + first, hits_buffer.mapped, count * sizeof(render::RayHit));
        }
        return true;
    }
};

} // namespace

std::unique_ptr<render::RayBackend> make_ray_device(std::string_view adapter, std::string& reason) {
    auto device = std::make_unique<VulkanRays>();
    if (device->init(adapter)) return device;
    reason = device->error();
    return {};
}

} // namespace oe::drivers
