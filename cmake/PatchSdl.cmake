# Run on SDL's fetched source (cmake/Dependencies.cmake), D-157. SDL_GPU's Vulkan driver looks for a
# texture in the list of all textures of the command buffer each time one is bound. With BFERF's 1,000
# or so textures a frame that was a sixth of the game's processor time. A small table of the last ones
# replaces the search. A texture that misses it is listed again, which is harmless: every entry holds
# its own reference and gives it back when the command buffer is done.
set(file "${SOURCE_DIR}/src/gpu/vulkan/SDL_gpu_vulkan.c")
file(READ "${file}" text)
if(text MATCHES "OE_TRACK_SLOTS")
  return()
endif()

function(replace_once from to)
  string(FIND "${text}" "${from}" first)
  string(FIND "${text}" "${from}" last REVERSE)
  if(first EQUAL -1 OR NOT first EQUAL last)
    message(FATAL_ERROR "PatchSdl.cmake does not fit this SDL release: ${from}")
  endif()
  string(REPLACE "${from}" "${to}" result "${text}")
  set(text "${result}" PARENT_SCOPE)
endfunction()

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
file(WRITE "${file}" "${text}")
