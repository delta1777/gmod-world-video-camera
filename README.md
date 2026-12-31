# World Video Camera: recording module

Client module for the Garry's Mod addon **World Video Camera (MP4)**. It lets a camera placed in the game record real `.mp4` files. The Workshop does not accept DLL files, so the module is downloaded here.

**[Download the latest version](https://github.com/delta1777/gmod-world-video-camera/releases/latest)** (`world_video_camera_module.zip`)

## Installation

1. Close the game.
2. Open the game folder: Steam > Garry's Mod > Manage > Browse local files.
3. Copy the `garrysmod` folder from the archive over the one in the game folder. The files must end up here:
   - `garrysmod/lua/bin/gmcl_vcam_win64.dll` (64-bit game)
   - `garrysmod/lua/bin/gmcl_vcam_win32.dll` (32-bit game)
4. Start the game. To remove the module, delete these two files.

Windows only. The 32-bit version has been tested outside the game, but not yet in a 32-bit game.

## What it does

- Records H.264 and AAC with the encoder that is part of Windows. Nothing else has to be installed.
- Only creates new `.mp4` files, and only in `garrysmod/videos/camera` and in folders you confirmed in a Windows dialog. It never overwrites existing files.
- Any Lua code that runs on your client, including code from a server, can load the module, but it is bound by the same limits.

The source code is in `source`. Build it with Visual Studio 2022: `build.bat win64` or `build.bat win32`.

---

# Модуль записи для аддона «World Video Camera»

Клиентский модуль для Garry's Mod: с ним камера, поставленная в игре, пишет настоящие `.mp4`. Workshop не принимает DLL, поэтому модуль скачивается здесь.

**[Скачать последнюю версию](https://github.com/delta1777/gmod-world-video-camera/releases/latest)** (`world_video_camera_module.zip`)

## Установка

1. Закрой игру.
2. Открой папку игры: Steam > Garry's Mod > Управление > Просмотреть локальные файлы.
3. Скопируй папку `garrysmod` из архива поверх такой же в папке игры.
4. Запусти игру. Чтобы удалить модуль, удали `gmcl_vcam_win64.dll` и `gmcl_vcam_win32.dll` из `garrysmod/lua/bin`.

Только Windows. 32-битная версия проверена отдельно от игры, но не в самой 32-битной игре.
