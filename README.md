# Keep Body Armor Visible (GTA VI)

[![Build Keep Body Armor Visible](https://github.com/Yuskay0/Keep-Body-Armor-Visible-GTA-VI/actions/workflows/build.yml/badge.svg)](https://github.com/Yuskay0/Keep-Body-Armor-Visible-GTA-VI/actions/workflows/build.yml)
[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)
[![C++20](https://img.shields.io/badge/C%2B%2B20-x86__64--pc--windows--msvc-orange.svg)](src/keep_armor_visible.cpp)
[![LibertyCity.net](https://img.shields.io/badge/LibertyCity.net-GTA%20VI%20Mods-2ea44f)](https://libertycity.net/files/gta-6/251952-keep-body-armor-visible.html)

Simple mod for **GTA VI (build 1.0.2.1 · VODKA / VISE)** that keeps body armor visibly equipped on your character even after armor drops to 0 or after death/respawn — and lets you put on, remove, or switch between all 4 official store vests for Jason and Lucia anytime.

![Keep Body Armor Visible](assets/cover.jpg)

### Features
- **Body armor stays visible** — your vest no longer disappears when armor is shot down to 0 or after dying and respawning at the hospital.
- **Wear / remove anytime (`K`)** — toggle your vest on or off whenever you want like an accessory.
- **Switch between all 4 store vests (`J` / `L`)** — separate official store vest sets for **Jason** and **Lucia**, remembered independently across character switches and game restarts.
- **With or without armor protection** — set `grant_armor_protection = true` (default) to equip with armor protection, or `false` in `keep_armor_visible.toml` for a purely visual vest.
- Works only for the player — NPCs behave normally.

### Installation
1. Download the latest archive from [Releases](../../releases).
2. Drop `keep_armor_visible.asi` and `keep_armor_visible.toml` into your VODKA / VISE `mods\` folder (usually `%LOCALAPPDATA%\VODKA\mods\`).
3. Launch the game.

All keys and options can be customized in `keep_armor_visible.toml`.

---

## Описание (RU)

Простой мод для **GTA VI (билд 1.0.2.1 · VODKA / VISE)**, с которым бронежилет больше не пропадает с персонажа, когда броню сбивают до 0 или после смерти/больницы — плюс его можно надевать, снимать и переключать в любой момент как аксессуар.

### Возможности
- **Бронежилет остаётся на персонаже** — не исчезает при падении брони до 0 и сам возвращается после смерти и возрождения у больницы.
- **Надеть / снять в любой момент (`K`)** — можно носить жилет как обычный аксессуар.
- **Переключение между всеми 4 магазинными брониками (`J` / `L`)** — отдельные наборы официальных бронежилетов для **Джейсона** и **Люсии**, выбор сохраняется для каждого персонажа и после перезапуска игры.
- **С бронёй или чисто визуально** — параметр `grant_armor_protection = true` (по умолчанию) выдаёт жилет с бронёй, а `false` в `keep_armor_visible.toml` делает его чисто визуальным аксессуаром без выдачи брони.
- Работает только на игрока — у NPC всё как в оригинале.

### Установка
1. Скачайте последний архив из раздела [Releases](../../releases).
2. Закиньте `keep_armor_visible.asi` и `keep_armor_visible.toml` в папку `mods\` лаунчера VODKA / VISE (обычно `%LOCALAPPDATA%\VODKA\mods\`).
3. Запускайте игру.

Все клавиши и параметры настраиваются в `keep_armor_visible.toml`.

## Build from source

Requires Visual Studio 2022 Build Tools (x64):

```powershell
powershell -ExecutionPolicy Bypass -File .\build.ps1
```

## License

[MIT](LICENSE)
