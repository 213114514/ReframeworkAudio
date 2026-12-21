#include <Windows.h>
#include <mutex>
#include <map>
#include <string>
#include <cstring>

#include "reframework/API.h"

// SoLoud audio engine (miniaudio backend)
#include "soloud.h"
#include "soloud_wav.h"

#include <sol/sol.hpp>

// REFramework API function pointers
static const REFrameworkPluginFunctions* g_functions = nullptr;

// SoLoud engine singleton (shared by all voices)
static SoLoud::Soloud g_soloud;

// Per-audio data: one Wav source + default params
typedef struct AudioData {
    SoLoud::Wav* wav;      // decoded PCM data (fully loaded into memory)
    int volume;            // default volume (0-128)
    double speed;          // default playback rate (1.0 = normal)
    SoLoud::handle handle; // voice handle for current playback (0 = not playing)
} AudioData;

// Audio registry + mutex
static std::mutex g_audioMutex;
static std::map<std::string, AudioData> g_audioList;
// Name of the currently playing "main" audio. playAudio() keeps only one
// main audio at a time; playAudioConcurrent() does not touch this.
static std::string g_mainName;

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

// Map 0-128 volume to SoLoud 0-1.0
static float volumeToSoLoud(int v) {
    if (v < 0) v = 0;
    if (v > 128) v = 128;
    return (float)v / 128.0f;
}

// Check if a handle is still a valid voice
static bool handleValid(SoLoud::handle h) {
    return h != 0 && g_soloud.isValidVoiceHandle(h);
}

// Load audio (WAV/OGG/MP3 handled by SoLoud built-in decoders)
static bool loadAudio(std::string name, std::string path) {
    std::lock_guard<std::mutex> lock(g_audioMutex);
    if (g_audioList.count(name) > 0) {
        logError("Audio " + name + " already exists");
        return true;
    }
    SoLoud::Wav* wav = new SoLoud::Wav();
    SoLoud::result res = wav->load(path.c_str());
    if (res != 0) {
        logError("Failed to load " + path + " (soloud result=" + std::to_string(res) + ")");
        delete wav;
        return false;
    }
    AudioData audio;
    audio.wav = wav;
    audio.volume = 128;
    audio.speed = 1.0;
    audio.handle = 0;
    g_audioList[name] = audio;
    return true;
}

// Play audio as the "main" audio. Only one main audio plays at a time;
// every call immediately stops whatever main audio was playing before
// (even if it is the same name, i.e. re-playing restarts from the beginning).
// Non-looping. This restores the original single-channel (Mix_Music) semantics.
static bool playAudio(std::string name) {
    std::lock_guard<std::mutex> lock(g_audioMutex);
    if (g_audioList.count(name) == 0) {
        logError("Audio " + name + " does not exist");
        return false;
    }
    // Stop the previous main audio unconditionally, so the new play always
    // interrupts the old one (including re-playing the same name from 0).
    if (!g_mainName.empty()) {
        auto it = g_audioList.find(g_mainName);
        if (it != g_audioList.end() && handleValid(it->second.handle)) {
            g_soloud.stop(it->second.handle);
        }
        g_mainName.clear();
    }
    AudioData* audio = &g_audioList[name];
    // play(audioSource, volume, pan, paused)
    SoLoud::handle h = g_soloud.play(*audio->wav, volumeToSoLoud(audio->volume), 0.0f, false);
    if (h == 0) {
        logError("Failed to play " + name);
        return false;
    }
    g_soloud.setRelativePlaySpeed(h, (float)audio->speed);
    audio->handle = h;
    g_mainName = name;
    return true;
}

// Play audio concurrently. Unlike playAudio(), this does NOT stop any other
// playing audio; every call launches a new independent voice. Use for SFX
// or overlapping sounds. This audio's own handle is overwritten each call,
// so pause/seek/volume-by-name only affects the latest concurrent voice.
static bool playAudioConcurrent(std::string name) {
    std::lock_guard<std::mutex> lock(g_audioMutex);
    if (g_audioList.count(name) == 0) {
        logError("Audio " + name + " does not exist");
        return false;
    }
    AudioData* audio = &g_audioList[name];
    SoLoud::handle h = g_soloud.play(*audio->wav, volumeToSoLoud(audio->volume), 0.0f, false);
    if (h == 0) {
        logError("Failed to play " + name);
        return false;
    }
    g_soloud.setRelativePlaySpeed(h, (float)audio->speed);
    audio->handle = h;
    return true;
}

// Pause (only pauses the current voice of this audio)
static bool pauseAudio(std::string name) {
    std::lock_guard<std::mutex> lock(g_audioMutex);
    if (g_audioList.count(name) == 0) {
        logError("Audio " + name + " does not exist");
        return false;
    }
    AudioData* audio = &g_audioList[name];
    if (!handleValid(audio->handle)) {
        logError("Audio " + name + " is not playing");
        return false;
    }
    g_soloud.setPause(audio->handle, true);
    return true;
}

// Resume
static bool resumeAudio(std::string name) {
    std::lock_guard<std::mutex> lock(g_audioMutex);
    if (g_audioList.count(name) == 0) {
        logError("Audio " + name + " does not exist");
        return false;
    }
    AudioData* audio = &g_audioList[name];
    if (!handleValid(audio->handle)) {
        logError("Audio " + name + " is not playing");
        return false;
    }
    g_soloud.setPause(audio->handle, false);
    return true;
}

// Seek (position in seconds)
static bool seekAudio(std::string name, double position) {
    std::lock_guard<std::mutex> lock(g_audioMutex);
    if (g_audioList.count(name) == 0) {
        logError("Audio " + name + " does not exist");
        return false;
    }
    if (position < 0) {
        logError("Invalid seek position");
        return false;
    }
    AudioData* audio = &g_audioList[name];
    if (!handleValid(audio->handle)) {
        logError("Audio " + name + " is not playing");
        return false;
    }
    g_soloud.seek(audio->handle, (float)position);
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
    // Apply immediately if this audio is currently playing
    if (handleValid(audio->handle)) {
        g_soloud.setVolume(audio->handle, volumeToSoLoud(volume));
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
    // Apply immediately if this audio is currently playing
    if (handleValid(audio->handle)) {
        g_soloud.setRelativePlaySpeed(audio->handle, (float)rate);
    }
    return true;
}

// Get playback speed
static double getAudioSpeed(std::string name) {
    std::lock_guard<std::mutex> lock(g_audioMutex);
    if (g_audioList.count(name) == 0) {
        return -1.0;
    }
    return g_audioList[name].speed;
}

// Get current position (seconds)
static double getCurrentPosition(std::string name) {
    std::lock_guard<std::mutex> lock(g_audioMutex);
    if (g_audioList.count(name) == 0) {
        return -1.0;
    }
    AudioData* audio = &g_audioList[name];
    if (!handleValid(audio->handle)) {
        return 0.0;
    }
    return (double)g_soloud.getStreamTime(audio->handle);
}

// Get total duration (seconds)
static double getAudioSize(std::string name) {
    std::lock_guard<std::mutex> lock(g_audioMutex);
    if (g_audioList.count(name) == 0) {
        return -1.0;
    }
    return (double)g_audioList[name].wav->getLength();
}

// Release audio resource
static void freeAudio(std::string name) {
    std::lock_guard<std::mutex> lock(g_audioMutex);
    if (g_audioList.count(name) == 0) {
        return;
    }
    AudioData* audio = &g_audioList[name];
    // Stop the voice if still playing
    if (handleValid(audio->handle)) {
        g_soloud.stop(audio->handle);
    }
    // If this was the main audio, clear the main-name tracking
    if (g_mainName == name) {
        g_mainName.clear();
    }
    delete audio->wav;
    g_audioList.erase(name);
}

// Lua state created callback - register audio functions into Lua globals
static void onLuaStateCreated(lua_State* L) {
    sol::state_view lua(L);
    lua.set_function("loadAudio", loadAudio);
    lua.set_function("playAudio", playAudio);
    lua.set_function("playAudioConcurrent", playAudioConcurrent);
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

    // Initialize SoLoud engine (miniaudio backend, CLIP_ROUNDOFF)
    SoLoud::result res = g_soloud.init(
        SoLoud::Soloud::CLIP_ROUNDOFF,
        SoLoud::Soloud::MINIAUDIO
    );
    if (res != SoLoud::SO_NO_ERROR) {
        logError(std::string("SoLoud init failed (result=") + std::to_string(res) + ")");
        return false;
    }
    // Use catmull-rom resampler for better pitch-shift quality (replaces old SDL_mixer linear interpolation)
    g_soloud.setMainResampler(SoLoud::Soloud::RESAMPLER_CATMULLROM);

    if (!g_functions->on_lua_state_created(onLuaStateCreated)) {
        logError("Failed to register on_lua_state_created");
        g_soloud.deinit();
        return false;
    }

    logInfo("ReframeworkAudio plugin initialized (SoLoud/miniaudio)");
    return true;
}
