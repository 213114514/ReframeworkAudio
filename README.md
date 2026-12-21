# ReframeworkAudio

reframework 的 Lua 脚本音频组件，可实现游戏内播放音频的功能。基于 SoLoud（miniaudio 后端）实现，支持 ogg / wav / mp3 格式，支持播放控制、音量、进度跳转与变速。

## 功能列表

| 函数 | 功能 | 用法 |
| --- | --- | --- |
| `loadAudio(name, path)` | 加载音频文件（支持 ogg / wav / mp3）到内存 | `loadAudio('test', 'music/test.ogg')` |
| `playAudio(name)` | 播放主音频（非循环）；同一时刻只有一段主音频在播，播新的会停掉旧的 | `playAudio('test')` |
| `playAudioConcurrent(name)` | 并发播放；不会停掉任何正在播放的音频，每次调用独立起一路新声音 | `playAudioConcurrent('sfx')` |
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

- **格式支持**：`loadAudio` 可加载 ogg、wav 和 mp3 格式；SoLoud 内置 dr_flac / dr_mp3 / dr_wav / stb_vorbis 解码器，无需额外依赖。
- **音量**：`setVolume` 取值范围 0-128（映射到 SoLoud 的 0-1.0）。
- **变速**：`setAudioSpeed` 取值为速率倍率（1.0=原速，必须大于 0）；使用 SoLoud 内置 Catmull-Rom 重采样器，变速时音调同步变化（非"变速不变调"），音质优于原 SDL_mixer 自写线性插值。
- **播放模式**：`playAudio` 保持单声道主播放语义（同一时刻只有一段主音频，播新停旧），与原 SDL_mixer 的 `Mix_Music` 行为一致；如需重叠播放（如音效），使用 `playAudioConcurrent`，每次调用独立起一路 voice，互不干扰。
