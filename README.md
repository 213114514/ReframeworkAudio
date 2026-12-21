# ReframeworkAudio

reframework 的 Lua 脚本音频组件，可实现游戏内播放音频的功能。基于 SDL2_mixer 实现，支持 ogg / wav / mp3 格式，支持播放控制、音量、进度跳转与变速。

## 功能列表

| 函数 | 功能 | 用法 |
| --- | --- | --- |
| `loadAudio(name, path)` | 加载音频文件（支持 ogg / wav / mp3）到内存 | `loadAudio('test', 'music/test.ogg')` |
| `playAudio(name)` | 播放指定音频（非循环，播放完自动停止） | `playAudio('test')` |
| `pauseAudio(name)` | 暂停当前正在播放的音频 | `pauseAudio('test')` |
| `resumeAudio(name)` | 从暂停处继续播放 | `resumeAudio('test')` |
| `seekAudio(name, position)` | 跳转到指定秒数（仅对正在播放的音频生效） | `seekAudio('test', 10.5)` |
| `setVolume(name, volume)` | 设置音量，范围 0-128（128 为最大） | `setVolume('test', 96)` |
| `setAudioSpeed(name, rate)` | 设置播放速率（1.0=原速，>1 加速，<1 减速） | `setAudioSpeed('test', 1.5)` |
| `getCurrentPosition(name)` | 获取当前播放进度（返回秒数，未播放返回 0） | `local p = getCurrentPosition('test')` |
| `getAudioSize(name)` | 获取音频总时长（返回秒数） | `local d = getAudioSize('test')` |
| `getAudioSpeed(name)` | 获取当前播放速率 | `local s = getAudioSpeed('test')` |
| `deleteAudio(name)` | 释放已加载的音频资源 | `deleteAudio('test')` |

## 使用示例

```lua
-- 加载并播放
loadAudio('test', 'music/test.ogg')
playAudio('test')

-- 音量与变速
setVolume('test', 96)        -- 60% 音量
setAudioSpeed('test', 1.5)   -- 1.5 倍速

-- 控制进度
seekAudio('test', 5)          -- 跳转到第 5 秒
pauseAudio('test')            -- 暂停
resumeAudio('test')           -- 恢复

-- 释放资源
deleteAudio('test')
```

## 说明

- **格式支持**：`loadAudio` 可加载 ogg、wav 和 mp3 格式；mp3 需要 sdl2-mixer 启用 mpg123 特性（已在 `vcpkg.json` 中配置）。
- **音量**：`setVolume` 取值范围 0-128。
- **变速**：`setAudioSpeed` 取值为速率倍率（1.0=原速，必须大于 0），依赖 SDL2_mixer >= 2.6.0；该接口会同时改变音调（属于常规变调，非"变速不变调"）。
- **单声道限制**：SDL_mixer 的 `Mix_Music` 同时只能播放一首音频，因此同一时刻只能有一段音乐在播放。
