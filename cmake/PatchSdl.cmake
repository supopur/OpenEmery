# Run on SDL's fetched source (cmake/Dependencies.cmake), D-157. SDL_GPU's Vulkan driver looks for a
# texture in the list of all textures of the command buffer each time one is bound. With BFERF's 1,000
# or so textures a frame that was a sixth of the game's processor time. A small table of the last ones
# replaces the search. A texture that misses it is listed again, which is harmless: every entry holds
# its own reference and gives it back when the command buffer is done.
#
# The second change (D-158): a render target gets memory of its own and the driver is told so
# (VK_KHR_dedicated_allocation). NVIDIA compresses only such targets. SDL places them in shared blocks,
# and BFERF's multisampled scene then lost 2.3 of 11 ms on a GTX 1070 to clears, resolves and bandwidth.
#
# Each change is made once: a source that has it is left alone.
set(file "${SOURCE_DIR}/src/gpu/vulkan/SDL_gpu_vulkan.c")
file(READ "${file}" text)

function(replace_once from to)
  string(FIND "${text}" "${from}" first)
  string(FIND "${text}" "${from}" last REVERSE)
  if(first EQUAL -1 OR NOT first EQUAL last)
    message(FATAL_ERROR "PatchSdl.cmake does not fit this SDL release: ${from}")
  endif()
  string(REPLACE "${from}" "${to}" result "${text}")
  set(text "${result}" PARENT_SCOPE)
endfunction()

if(NOT text MATCHES "OE_TRACK_SLOTS")
replace_once("    Sint32 usedTextureCapacity;\n"
             "    Sint32 usedTextureCapacity;\n#define OE_TRACK_SLOTS 1024\n    VulkanTexture *recentTextures[OE_TRACK_SLOTS];\n")
replace_once("    VulkanTexture *texture)
{
    TRACK_RESOURCE(
        texture,
        VulkanTexture *,
        usedTextures,
        usedTextureCount,
        usedTextureCapacity,
        texture->referenceCount);
}"
             "    VulkanTexture *texture)
{
    const size_t slot = (((size_t)texture >> 4) ^ ((size_t)texture >> 14)) % OE_TRACK_SLOTS;
    if (commandBuffer->recentTextures[slot] == texture) {
        return;
    }
    commandBuffer->recentTextures[slot] = texture;
    if (commandBuffer->usedTextureCount == commandBuffer->usedTextureCapacity) {
        commandBuffer->usedTextureCapacity *= 2;
        commandBuffer->usedTextures = SDL_realloc(
            commandBuffer->usedTextures,
            commandBuffer->usedTextureCapacity * sizeof(VulkanTexture *));
    }
    commandBuffer->usedTextures[commandBuffer->usedTextureCount] = texture;
    commandBuffer->usedTextureCount += 1;
    SDL_AtomicIncRef(&texture->referenceCount);
}")
replace_once("    commandBuffer->usedTextureCount = 0;\n    commandBuffer->usedTextures"
             "    commandBuffer->usedTextureCount = 0;\n    SDL_zeroa(commandBuffer->recentTextures);\n    commandBuffer->usedTextures")
replace_once("(void)SDL_AtomicDecRef(&commandBuffer->usedTextures[i]->referenceCount);
    }
    commandBuffer->usedTextureCount = 0;"
             "(void)SDL_AtomicDecRef(&commandBuffer->usedTextures[i]->referenceCount);
    }
    commandBuffer->usedTextureCount = 0;
    SDL_zeroa(commandBuffer->recentTextures);")
endif()

if(NOT text MATCHES "OE_DEDICATED_TARGET")
replace_once("    Uint8 MSFT_layered_driver;\n"
             "    Uint8 MSFT_layered_driver;\n    Uint8 KHR_get_memory_requirements2;\n    Uint8 KHR_dedicated_allocation;\n")
replace_once("else CHECK(MSFT_layered_driver) else"
             "else CHECK(MSFT_layered_driver) else CHECK(KHR_get_memory_requirements2) else CHECK(KHR_dedicated_allocation) else")
replace_once("        supports->MSFT_layered_driver +\n"
             "        supports->MSFT_layered_driver +\n        supports->KHR_get_memory_requirements2 +\n        supports->KHR_dedicated_allocation +\n")
replace_once("    CHECK(MSFT_layered_driver)\n"
             "    CHECK(MSFT_layered_driver)\n    CHECK(KHR_get_memory_requirements2)\n    CHECK(KHR_dedicated_allocation)\n")
# The memory: never available to another resource, so it is freed with its image.
replace_once("    Uint8 isHostVisible,
    VulkanMemoryAllocation **pMemoryAllocation)
{"
             "    Uint8 isHostVisible,
    VkImage dedicatedImage, // may be VK_NULL_HANDLE
    VulkanMemoryAllocation **pMemoryAllocation)
{")
replace_once("    allocInfo.pNext = NULL;
    allocation->availableForAllocation = 1;
"
             "    VkMemoryDedicatedAllocateInfo dedicatedInfo;
    SDL_zero(dedicatedInfo);
    dedicatedInfo.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO;
    dedicatedInfo.image = dedicatedImage;
    allocInfo.pNext = dedicatedImage != VK_NULL_HANDLE ? &dedicatedInfo : NULL;
    allocation->availableForAllocation = dedicatedImage == VK_NULL_HANDLE;
")
replace_once("        isHostVisible,
        &allocation);"
             "        isHostVisible,
        dedicated ? image : VK_NULL_HANDLE,
        &allocation);")
replace_once("    VkImage image,
    VulkanMemoryUsedRegion **usedRegion)
{"
             "    VkImage image,
    bool renderTarget,
    VulkanMemoryUsedRegion **usedRegion)
{
#define OE_DEDICATED_TARGET 1048576 // bytes: smaller ones gain nothing")
replace_once("            false,
            VK_NULL_HANDLE,
            image,
            usedRegion);"
             "            renderTarget && renderer->supports.KHR_get_memory_requirements2 &&
                renderer->supports.KHR_dedicated_allocation &&
                memoryRequirements.size >= OE_DEDICATED_TARGET,
            VK_NULL_HANDLE,
            image,
            usedRegion);")
replace_once("        texture->image,
        &texture->usedRegion);"
             "        texture->image,
        (vkUsageFlags & (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT)) != 0,
        &texture->usedRegion);")
endif()
file(WRITE "${file}" "${text}")
