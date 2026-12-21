#include <Windows.h>
#include <mutex>
#include <map>
#include <string>

#include "reframework/API.h"

#define SDL_MAIN_HANDLED
#include "SDL2/SDL.h"
#include "SDL2/SDL_mixer.h"

#include <sol/sol.hpp>

// REFramework API function pointers
static const REFrameworkPluginFunctions* g_functions = nullptr;

// Audio data structure (using Mix_Music for position query & seek)
typedef struct AudioData {
    Mix_Music* music;   // music handle (streamed decode, supports MP3/OGG/WAV)
    int volume;         // volume (0-128)
    double speed;       // playback rate (1.0 = normal, >1 faster, <1 slower)
} AudioData;

// Audio registry, mutex, and currently playing name
static std::mutex g_audioMutex;
static std::map<std::string, AudioData> g_audioList;
static std::string g_currentName;

// Global playback rate used by the registered effect callback.
// The effect runs on the audio thread, so keep it plain double (atomic read).
static double g_globalSpeed = 1.0;

// Resampler state: fractional sample offset within the input PCM stream.
// We process 16-bit stereo interleaved samples (MIX_DEFAULT_FORMAT = AUDIO_S16LSB).
static Uint32 g_resamplePos = 0;   // integer part of position in sample frames
static double g_resampleFrac = 0.0; // fractional part [0,1)

// Log helpers
static void logInfo(const std::string& msg) {
    if (g_functions && g_functions->log_info) {
        g_functions->log_info("[ReframeworkAudio] %s", msg.c_str());
    }
}

static void logError(const std::string& msg) {
    if (g_functions && g_functions->log_error) {
        g_functions->log_error("[ReframeworkAudio] %s", msg.c_str());
    }
}

// Audio effect: linear-interpolation speed change.
// input: source PCM buffer (16-bit signed stereo interleaved).
// output: must have at least the same number of bytes available; we overwrite it in place.
// Note: this effect changes the number of samples produced for the same number consumed.
// Since SDL_mixer expects output_len == input_len, we implement it by *skipping/repeating*
// source samples so the output buffer stays the same length (simple "speed change" without
// buffer reallocation). This is acceptable for a Lua-driven game audio component.
static void SDLCALL speedEffect(int /*chan*/, void* stream, int len, void* /*userdata*/) {
    // Only process 16-bit stereo. If format/stride differs, do nothing.
    const int channels = 2;
    const int bytesPerSample = 2; // S16
    const int frameSize = channels * bytesPerSample;
    if (len % frameSize != 0) return;

    int frameCount = len / frameSize;
    double rate = g_globalSpeed;
    if (rate <= 0.0) rate = 1.0;

    Sint16* samples = reinterpret_cast<Sint16*>(stream);
    // Walk through the source frame by frame. For each *output* frame we read source
    // at position = pos + frac, interpolate, then advance pos by rate.
    for (int outFrame = 0; outFrame < frameCount; ++outFrame) {
        double srcPos = g_resamplePos + g_resampleFrac;
        int idx0 = (int)srcPos;
        double frac = srcPos - idx0;
        int idx1 = idx0 + 1;

        // Clamp indices to available buffer
        if (idx1 >= frameCount) idx1 = frameCount - 1;
        if (idx0 >= frameCount) idx0 = frameCount - 1;

        for (int ch = 0; ch < channels; ++ch) {
            Sint16 s0 = samples[idx0 * channels + ch];
            Sint16 s1 = samples[idx1 * channels + ch];
            int mixed = (int)(s0 + (s1 - s0) * frac);
            if (mixed > 32767) mixed = 32767;
            if (mixed < -32768) mixed = -32768;
            samples[outFrame * channels + ch] = (Sint16)mixed;
        }

        g_resampleFrac += rate;
        while (g_resampleFrac >= 1.0) {
            g_resampleFrac -= 1.0;
            g_resamplePos++;
        }
    }
}

// Register/clear effect helper
static void applySpeedEffect(bool enable) {
    if (enable) {
        Mix_RegisterEffect(MIX_CHANNEL_POST, speedEffect, nullptr, nullptr);
    } else {
        Mix_UnregisterEffect(MIX_CHANNEL_POST, speedEffect);
    }
}

// Load audio (WAV/OGG/MP3 supported by SDL_mixer)
static bool loadAudio(std::string name, std::string path) {
    std::lock_guard<std::mutex> lock(g_audioMutex);
    if (g_audioList.count(name) > 0) {
        logError("Audio " + name + " already exists");
        return true;
    }
    AudioData audio;
    audio.music = Mix_LoadMUS(path.c_str());
    if (audio.music == NULL) {
        logError("Failed to load " + path + " : " + std::string(Mix_GetError()));
        return false;
    }
    audio.volume = 128;
    audio.speed = 1.0;
    g_audioList[name] = audio;
    return true;
}

// Play audio
static bool playAudio(std::string name) {
    std::lock_guard<std::mutex> lock(g_audioMutex);
    if (g_audioList.count(name) == 0) {
        logError("Audio " + name + " does not exist");
        return false;
    }
    AudioData* audio = &g_audioList[name];
    if (Mix_PlayMusic(audio->music, 0) == -1) {
        logError("Failed to play " + name + " : " + std::string(Mix_GetError()));
        return false;
    }
    Mix_VolumeMusic(audio->volume);
    // Restore per-audio speed into the global rate used by the effect
    g_globalSpeed = audio->speed;
    g_resamplePos = 0;
    g_resampleFrac = 0.0;
    g_currentName = name;
    return true;
}

// Pause
static bool pauseAudio(std::string name) {
    std::lock_guard<std::mutex> lock(g_audioMutex);
    if (g_audioList.count(name) == 0) {
        logError("Audio " + name + " does not exist");
        return false;
    }
    if (g_currentName != name) {
        logError("Audio " + name + " is not playing");
        return false;
    }
    Mix_PauseMusic();
    return true;
}

// Resume
static bool resumeAudio(std::string name) {
    std::lock_guard<std::mutex> lock(g_audioMutex);
    if (g_audioList.count(name) == 0) {
        logError("Audio " + name + " does not exist");
        return false;
    }
    if (g_currentName != name) {
        logError("Audio " + name + " is not playing");
        return false;
    }
    Mix_ResumeMusic();
    return true;
}

// Seek (position in seconds)
static bool seekAudio(std::string name, double position) {
    std::lock_guard<std::mutex> lock(g_audioMutex);
    if (g_audioList.count(name) == 0) {
        logError("Audio " + name + " does not exist");
        return false;
    }
    if (g_currentName != name) {
        logError("Audio " + name + " is not playing");
        return false;
    }
    if (position < 0) {
        logError("Invalid seek position");
        return false;
    }
    Mix_SetMusicPosition(position);
    return true;
}

// Volume (0-128)
static bool setVolume(std::string name, int volume) {
    std::lock_guard<std::mutex> lock(g_audioMutex);
    if (g_audioList.count(name) == 0) {
        logError("Audio " + name + " does not exist");
        return false;
    }
    if (volume < 0 || volume > 128) {
        logError("Volume out of range (0-128)");
        return false;
    }
    AudioData* audio = &g_audioList[name];
    audio->volume = volume;
    if (g_currentName == name) {
        Mix_VolumeMusic(volume);
    }
    return true;
}

// Set playback speed (rate: 1.0=normal, >1 faster, <1 slower)
static bool setAudioSpeed(std::string name, double rate) {
    std::lock_guard<std::mutex> lock(g_audioMutex);
    if (g_audioList.count(name) == 0) {
        logError("Audio " + name + " does not exist");
        return false;
    }
    if (rate <= 0.0) {
        logError("Speed must be > 0");
        return false;
    }
    AudioData* audio = &g_audioList[name];
    audio->speed = rate;
    // Apply immediately if this audio is playing
    if (g_currentName == name) {
        g_globalSpeed = rate;
        // Reset resampler fractional offset to avoid a jump
        g_resampleFrac = 0.0;
    }
    return true;
}

// Get playback speed
static double getAudioSpeed(std::string name) {
    std::lock_guard<std::mutex> lock(g_audioMutex);
    if (g_audioList.count(name) == 0) {
        logError("Audio " + name + " does not exist");
        return -1.0;
    }
    return g_audioList[name].speed;
}

// Get current position (seconds)
static double getCurrentPosition(std::string name) {
    std::lock_guard<std::mutex> lock(g_audioMutex);
    if (g_audioList.count(name) == 0) {
        logError("Audio " + name + " does not exist");
        return -1.0;
    }
    if (g_currentName != name) {
        return 0.0;
    }
    return Mix_GetMusicPosition(g_audioList[name].music);
}

// Get total duration (seconds)
static double getAudioSize(std::string name) {
    std::lock_guard<std::mutex> lock(g_audioMutex);
    if (g_audioList.count(name) == 0) {
        logError("Audio " + name + " does not exist");
        return -1.0;
    }
    return Mix_MusicDuration(g_audioList[name].music);
}

// Release audio resource
static void freeAudio(std::string name) {
    std::lock_guard<std::mutex> lock(g_audioMutex);
    if (g_audioList.count(name) == 0) {
        return;
    }
    if (g_currentName == name) {
        Mix_HaltMusic();
        g_currentName.clear();
    }
    Mix_FreeMusic(g_audioList[name].music);
    g_audioList.erase(name);
}

// Lua state created callback - register audio functions into Lua globals
static void onLuaStateCreated(lua_State* L) {
    sol::state_view lua(L);
    lua.set_function("loadAudio", loadAudio);
    lua.set_function("playAudio", playAudio);
    lua.set_function("pauseAudio", pauseAudio);
    lua.set_function("resumeAudio", resumeAudio);
    lua.set_function("seekAudio", seekAudio);
    lua.set_function("setVolume", setVolume);
    lua.set_function("getCurrentPosition", getCurrentPosition);
    lua.set_function("getAudioSize", getAudioSize);
    lua.set_function("deleteAudio", freeAudio);
    lua.set_function("setAudioSpeed", setAudioSpeed);
    lua.set_function("getAudioSpeed", getAudioSpeed);
    logInfo("Lua audio functions registered");
}

// REFramework plugin version declaration
extern "C" __declspec(dllexport) void reframework_plugin_required_version(REFrameworkPluginVersion* version) {
    version->major = REFRAMEWORK_PLUGIN_VERSION_MAJOR;
    version->minor = REFRAMEWORK_PLUGIN_VERSION_MINOR;
    version->patch = REFRAMEWORK_PLUGIN_VERSION_PATCH;
    version->game_name = nullptr;
}

// REFramework plugin initialize
extern "C" __declspec(dllexport) bool reframework_plugin_initialize(const REFrameworkPluginInitializeParam* param) {
    g_functions = param->functions;

    if (SDL_Init(SDL_INIT_AUDIO) < 0) {
        logError(std::string("SDL init failed: ") + SDL_GetError());
        return false;
    }

    if (Mix_OpenAudio(22050, MIX_DEFAULT_FORMAT, 2, 4096) < 0) {
        logError(std::string("SDL_mixer init failed: ") + Mix_GetError());
        return false;
    }

    int mixFlags = MIX_INIT_OGG | MIX_INIT_MP3;
    int inited = Mix_Init(mixFlags);
    if ((inited & MIX_INIT_OGG) == 0) {
        logError(std::string("OGG decoder init failed: ") + Mix_GetError());
    }
    if ((inited & MIX_INIT_MP3) == 0) {
        logError(std::string("MP3 decoder init failed: ") + Mix_GetError());
    }

    // Register the speed-change effect on the post-mix channel (processes final stereo PCM)
    applySpeedEffect(true);

    if (!g_functions->on_lua_state_created(onLuaStateCreated)) {
        logError("Failed to register on_lua_state_created");
        return false;
    }

    logInfo("ReframeworkAudio plugin initialized");
    return true;
}
