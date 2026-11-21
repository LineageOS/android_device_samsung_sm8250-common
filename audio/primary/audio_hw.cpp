/*
 * SPDX-FileCopyrightText: 2026 The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#define LOG_TAG "audio_hw_sm8250"

#include <dlfcn.h>
#include <string.h>

#include <atomic>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include <cutils/properties.h>
#include <cutils/str_parms.h>
#include <hardware/audio.h>
#include <hardware/hardware.h>
#include <log/log.h>
#include <tinyalsa/asoundlib.h>

namespace {

constexpr char kStockLibPath[] = "/vendor/lib/hw/audio.primary.kona.so";
constexpr char kSoundBoosterLibPath[] = "lib_SoundBooster_ver1050.so";
constexpr char kSoundBoosterParamPath[] = "/vendor/etc/SoundBoosterParam.txt";

constexpr int kSlotPositions0[] = {0, 1, 0, 1};
constexpr int kSlotPositions90[] = {1, 1, 0, 0};
constexpr int kSlotPositions180[] = {1, 0, 1, 0};
constexpr int kSlotPositions270[] = {0, 0, 1, 1};

// SoundBooster mode used by the stock SoundBooster effect.
constexpr int kSoundBoosterMode = 2;
constexpr int kSoundBoosterBitDepth16 = 0;
constexpr int kSoundBoosterBitDepth824 = 1;

std::mutex gHookLock;

hw_module_t* gStockModule;
int (*gStockSetParameters)(audio_hw_device*, const char*);
int (*gStockSetMode)(audio_hw_device*, audio_mode_t);
int (*gStockOpenOutputStream)(audio_hw_device*, audio_io_handle_t, audio_devices_t,
                              audio_output_flags_t, audio_config*, audio_stream_out**, const char*);
void (*gStockCloseOutputStream)(audio_hw_device*, audio_stream_out*);
int (*gStockCreateAudioPatch)(audio_hw_device*, unsigned int, const audio_port_config*,
                              unsigned int, const audio_port_config*, audio_patch_handle_t*);
int (*gStockReleaseAudioPatch)(audio_hw_device*, audio_patch_handle_t);
ssize_t (*gStockOutWrite)(audio_stream_out*, const void*, size_t);

std::atomic<audio_mode_t> gMode = AUDIO_MODE_NORMAL;

struct SoundBoosterLib {
    void* (*create)(int mode);
    void (*destroy)(void* sb);
    int (*init)(void* sb, int bitDepth);
    int (*samplingRateConfig)(void* sb, int sampleRate);
    int (*loadParameter)(void* sb, const char* path, bool engMode, float* volumeTable);
    int (*buffClear)(void* sb);
    int (*exe)(void* sb, void* out, const void* in, int frames, float volume);
} gSb;
bool gSbLoaded;

struct StreamContext {
    audio_io_handle_t io = AUDIO_IO_HANDLE_NONE;
    audio_devices_t devices = AUDIO_DEVICE_NONE;
    void* sb = nullptr;
    int enabled = -1;
    std::vector<uint8_t> buffer;
};

std::mutex gStreamsLock;
std::map<audio_stream_out*, StreamContext> gStreams;
// Output each audio patch routes, to clear its devices when the patch is released.
std::map<audio_patch_handle_t, audio_io_handle_t> gPatches;

void setStreamDevices(audio_io_handle_t io, audio_devices_t devices) {
    for (auto& [stream, ctx] : gStreams) {
        if (ctx.io == io) {
            ctx.devices = devices;
        }
    }
}

bool loadSoundBooster() {
    const auto handle = dlopen(kSoundBoosterLibPath, RTLD_NOW);

    if (handle == nullptr) {
        ALOGW("Failed to dlopen %s: %s", kSoundBoosterLibPath, dlerror());
        return false;
    }

    const auto sym = [handle](const char* name) {
        const auto ptr = dlsym(handle, name);

        if (ptr == nullptr) {
            ALOGE("Failed to find %s in %s", name, kSoundBoosterLibPath);
        }

        return ptr;
    };

#define LOAD(field, name) gSb.field = reinterpret_cast<decltype(gSb.field)>(sym(name))
    LOAD(create, "_ZN30SoundBooster_Interface_Factory6CreateEi");
    LOAD(destroy, "_ZN30SoundBooster_Interface_Factory7DestroyEP25SoundBooster_Interface_IF");
    LOAD(init, "_ZN22SoundBooster_Interface4InitE13SB_BitDepth_T");
    LOAD(samplingRateConfig, "_ZN22SoundBooster_Interface18SamplingRateConfigEi");
    LOAD(loadParameter, "_ZN22SoundBooster_Interface13LoadParameterEPKcbPf");
    LOAD(buffClear, "_ZN22SoundBooster_Interface9BuffClearEv");
    LOAD(exe, "_ZN22SoundBooster_Interface3ExeEPvPKvif");
#undef LOAD

    if (!gSb.create || !gSb.destroy || !gSb.init || !gSb.samplingRateConfig ||
        !gSb.loadParameter || !gSb.buffClear || !gSb.exe) {
        dlclose(handle);
        return false;
    }

    return true;
}

void* createSoundBooster(uint32_t sampleRate, int bitDepth) {
    const auto sb = gSb.create(kSoundBoosterMode);

    if (sb == nullptr) {
        return nullptr;
    }

    gSb.init(sb, bitDepth);
    gSb.samplingRateConfig(sb, sampleRate);
    gSb.loadParameter(sb, kSoundBoosterParamPath, false, nullptr);

    return sb;
}

void setMixerValueByName(mixer* mixer, const char* name, int value) {
    const auto ctl = mixer_get_ctl_by_name(mixer, name);

    if (ctl == nullptr) {
        ALOGE("Failed to find mixer ctl for %s", name);
        return;
    }

    if (mixer_ctl_set_value(ctl, 0, value) < 0) {
        ALOGE("Failed to set ctl value %d for %s", value, name);
    }
}

void setSlotPositions(const int* values) {
    const auto mixer = mixer_open(0);

    if (mixer == nullptr) {
        ALOGE("Failed to open mixer");
        return;
    }

    setMixerValueByName(mixer, "FL ASPRX1 Slot Position", values[0]);
    setMixerValueByName(mixer, "FR ASPRX1 Slot Position", values[1]);
    setMixerValueByName(mixer, "RL ASPRX1 Slot Position", values[2]);
    setMixerValueByName(mixer, "RR ASPRX1 Slot Position", values[3]);

    mixer_close(mixer);
}

int adevSetParameters(audio_hw_device* dev, const char* kvpairs) {
    const auto parms = str_parms_create_str(kvpairs);

    if (parms == nullptr) {
        return gStockSetParameters(dev, kvpairs);
    }

    std::string params = kvpairs;
    char value[32];

    if (str_parms_get_str(parms, "rotation", value, sizeof(value)) >= 0) {
        if (!strcmp(value, "0")) {
            setSlotPositions(kSlotPositions0);
        } else if (!strcmp(value, "90")) {
            setSlotPositions(kSlotPositions90);
        } else if (!strcmp(value, "180")) {
            setSlotPositions(kSlotPositions180);
        } else if (!strcmp(value, "270")) {
            setSlotPositions(kSlotPositions270);
        }

        // Rotation is handled entirely here, don't forward it to the stock HAL.
        str_parms_del(parms, "rotation");
        const auto str = str_parms_to_str(parms);
        params = str;
        free(str);
    }

    if (str_parms_get_str(parms, "bt_wbs", value, sizeof(value)) >= 0) {
        params += ";g_sco_samplerate=";
        params += !strcmp(value, "on") ? "16000" : "8000";
    }

    str_parms_destroy(parms);

    return gStockSetParameters(dev, params.c_str());
}

int adevSetMode(audio_hw_device* dev, audio_mode_t mode) {
    // Samsung sets the g_call_sim_slot audio parameter in the framework.
    // vendor.calls.slot_id{0,1} report 1 while that SIM is in a call, 0 otherwise.
    char simSlot1[PROPERTY_VALUE_MAX], simSlot2[PROPERTY_VALUE_MAX];

    property_get("vendor.calls.slot_id0", simSlot1, "");
    property_get("vendor.calls.slot_id1", simSlot2, "");

    // Wait until one SIM slot reports a call.
    if (mode == AUDIO_MODE_IN_CALL) {
        while (!strcmp(simSlot1, "0") && !strcmp(simSlot2, "0")) {
            property_get("vendor.calls.slot_id0", simSlot1, "");
            property_get("vendor.calls.slot_id1", simSlot2, "");
        }
    }

    if (!strcmp(simSlot1, "1")) {
        gStockSetParameters(dev, "g_call_sim_slot=0x01");
    } else if (!strcmp(simSlot2, "1")) {
        gStockSetParameters(dev, "g_call_sim_slot=0x02");
    }

    gMode = mode;

    return gStockSetMode(dev, mode);
}

ssize_t outWrite(audio_stream_out* stream, const void* buffer, size_t bytes) {
    const auto format = stream->common.get_format(&stream->common);
    const auto channels =
            audio_channel_count_from_out_mask(stream->common.get_channels(&stream->common));

    if (channels != 2 ||
        (format != AUDIO_FORMAT_PCM_16_BIT && format != AUDIO_FORMAT_PCM_8_24_BIT)) {
        return gStockOutWrite(stream, buffer, bytes);
    }

    const size_t frameSize = audio_bytes_per_sample(format) * 2;
    const size_t frames = bytes / frameSize;

    // Entries are only erased on close, which never races with writes to the same stream.
    audio_devices_t devices;
    StreamContext& ctx = [stream, &devices]() -> StreamContext& {
        std::lock_guard<std::mutex> lock(gStreamsLock);
        auto& ctx = gStreams[stream];
        devices = ctx.devices;
        return ctx;
    }();

    if (ctx.sb == nullptr) {
        ctx.sb = createSoundBooster(stream->common.get_sample_rate(&stream->common),
                                    format == AUDIO_FORMAT_PCM_8_24_BIT ? kSoundBoosterBitDepth824
                                                                        : kSoundBoosterBitDepth16);

        if (ctx.sb == nullptr) {
            return gStockOutWrite(stream, buffer, bytes);
        }
    }

    // Like the stock effect, only tune speaker-only playback outside of calls.
    const audio_mode_t mode = gMode;
    const int enabled = devices == AUDIO_DEVICE_OUT_SPEAKER && mode != AUDIO_MODE_IN_CALL &&
                        mode != AUDIO_MODE_IN_COMMUNICATION;

    // Drop state left over from before it was bypassed.
    if (enabled && ctx.enabled != enabled) {
        gSb.buffClear(ctx.sb);
    }
    ctx.enabled = enabled;

    if (!enabled) {
        return gStockOutWrite(stream, buffer, bytes);
    }

    ctx.buffer.resize(frames * frameSize);
    gSb.exe(ctx.sb, ctx.buffer.data(), buffer, frames, 0.0f);

    return gStockOutWrite(stream, ctx.buffer.data(), ctx.buffer.size());
}

int adevOpenOutputStream(audio_hw_device* dev, audio_io_handle_t handle, audio_devices_t devices,
                         audio_output_flags_t flags, audio_config* config,
                         audio_stream_out** stream_out, const char* address) {
    // HIDL versions before 7.1 represent spatializer outputs as FAST | DEEP_BUFFER.
    // The stock HAL prioritizes FAST, whose short buffers cannot sustain the
    // software spatializer. Select its buffered PCM path instead.
    if ((flags & (AUDIO_OUTPUT_FLAG_FAST | AUDIO_OUTPUT_FLAG_DEEP_BUFFER)) ==
        (AUDIO_OUTPUT_FLAG_FAST | AUDIO_OUTPUT_FLAG_DEEP_BUFFER)) {
        flags = static_cast<audio_output_flags_t>(flags & ~AUDIO_OUTPUT_FLAG_FAST);
    }

    const auto ret =
            gStockOpenOutputStream(dev, handle, devices, flags, config, stream_out, address);

    if (ret == 0 && gSbLoaded) {
        {
            std::lock_guard<std::mutex> lock(gStreamsLock);
            auto& ctx = gStreams[*stream_out];
            ctx.io = handle;
            ctx.devices = devices;
        }

        gStockOutWrite = (*stream_out)->write;
        (*stream_out)->write = outWrite;
    }

    return ret;
}

void adevCloseOutputStream(audio_hw_device* dev, audio_stream_out* stream) {
    {
        std::lock_guard<std::mutex> lock(gStreamsLock);
        const auto it = gStreams.find(stream);

        if (it != gStreams.end()) {
            if (it->second.sb != nullptr) {
                gSb.destroy(it->second.sb);
            }

            gStreams.erase(it);
        }
    }

    gStockCloseOutputStream(dev, stream);
}

// Track the devices each output is routed to, so SoundBooster only runs on the speaker.
int adevCreateAudioPatch(audio_hw_device* dev, unsigned int num_sources,
                         const audio_port_config* sources, unsigned int num_sinks,
                         const audio_port_config* sinks, audio_patch_handle_t* handle) {
    const auto ret =
            gStockCreateAudioPatch(dev, num_sources, sources, num_sinks, sinks, handle);

    if (ret == 0 && num_sources == 1 && sources[0].type == AUDIO_PORT_TYPE_MIX) {
        audio_devices_t devices = AUDIO_DEVICE_NONE;

        for (unsigned int i = 0; i < num_sinks; i++) {
            if (sinks[i].type == AUDIO_PORT_TYPE_DEVICE) {
                devices = static_cast<audio_devices_t>(devices | sinks[i].ext.device.type);
            }
        }

        std::lock_guard<std::mutex> lock(gStreamsLock);
        const auto io = sources[0].ext.mix.handle;
        const auto it = gPatches.find(*handle);

        // An updated patch may have moved to another output.
        if (it != gPatches.end() && it->second != io) {
            setStreamDevices(it->second, AUDIO_DEVICE_NONE);
        }

        gPatches[*handle] = io;
        setStreamDevices(io, devices);
    }

    return ret;
}

int adevReleaseAudioPatch(audio_hw_device* dev, audio_patch_handle_t handle) {
    {
        std::lock_guard<std::mutex> lock(gStreamsLock);
        const auto it = gPatches.find(handle);

        if (it != gPatches.end()) {
            setStreamDevices(it->second, AUDIO_DEVICE_NONE);
            gPatches.erase(it);
        }
    }

    return gStockReleaseAudioPatch(dev, handle);
}

int adevOpen(const hw_module_t* /* module */, const char* name, hw_device_t** device) {
    if (gStockModule == nullptr) {
        const auto handle = dlopen(kStockLibPath, RTLD_NOW);

        if (handle == nullptr) {
            ALOGE("Failed to dlopen %s: %s", kStockLibPath, dlerror());
            return -EINVAL;
        }

        gStockModule = static_cast<hw_module_t*>(dlsym(handle, HAL_MODULE_INFO_SYM_AS_STR));

        if (gStockModule == nullptr) {
            ALOGE("Failed to find %s in %s", HAL_MODULE_INFO_SYM_AS_STR, kStockLibPath);
            dlclose(handle);
            return -EINVAL;
        }

        gStockModule->dso = handle;
    }

    const auto ret = gStockModule->methods->open(gStockModule, name, device);

    if (ret != 0) {
        return ret;
    }

    // The stock HAL casts the device back to its private struct in every callback,
    // so hook the function pointers in place rather than wrapping the device.
    const auto adev = reinterpret_cast<audio_hw_device*>(*device);

    {
        std::lock_guard<std::mutex> lock(gHookLock);
        if (adev->set_parameters != adevSetParameters) {
            gStockSetParameters = adev->set_parameters;
            gStockSetMode = adev->set_mode;
            gStockOpenOutputStream = adev->open_output_stream;
            gStockCloseOutputStream = adev->close_output_stream;
            adev->set_parameters = adevSetParameters;
            adev->set_mode = adevSetMode;
            adev->open_output_stream = adevOpenOutputStream;
            adev->close_output_stream = adevCloseOutputStream;

            // Run SoundBooster on speaker playback, like the stock SoundBooster effect.
            if (adev->create_audio_patch != nullptr && adev->release_audio_patch != nullptr) {
                gStockCreateAudioPatch = adev->create_audio_patch;
                gStockReleaseAudioPatch = adev->release_audio_patch;
                adev->create_audio_patch = adevCreateAudioPatch;
                adev->release_audio_patch = adevReleaseAudioPatch;
                gSbLoaded = loadSoundBooster();
            }
        }
    }

    return 0;
}

hw_module_methods_t gModuleMethods = {
        .open = adevOpen,
};

}  // namespace

audio_module HAL_MODULE_INFO_SYM = {
        .common =
                {
                        .tag = HARDWARE_MODULE_TAG,
                        .module_api_version = AUDIO_MODULE_API_VERSION_0_1,
                        .hal_api_version = HARDWARE_HAL_API_VERSION,
                        .id = AUDIO_HARDWARE_MODULE_ID,
                        .name = "sm8250 audio HAL wrapper",
                        .author = "The LineageOS Project",
                        .methods = &gModuleMethods,
                },
};
