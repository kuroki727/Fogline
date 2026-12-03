# Дорожная карта

## Phase 1 — Foundation

Сборка CMake, Qt Quick, Overview / Servers / Logs / Settings, импорт VLESS, сохранение выбора, хранение профилей, темы, генерация Proxy-конфигурации и управление процессом sing-box. Сборка sing-box 1.14.6 обнаруживается и принимает сгенерированные конфигурации. Для завершения Stage A нужен прогон локального теста трафика в сессии, где доступны TCP и netlink.

## v0.2.0-dev — Networking & Interface

- Stage A — тесты Proxy на настоящем ядре. Запустить `core_manager_tests` с доступом к loopback, проверить окно в пользовательской Wayland-сессии.
- Stage B — добавлены SubscriptionManager, сохранение избранного и выбора, дополнительные URI, универсальный импорт и Subscriptions. Тест HTTP-загрузки ожидает доступ к loopback TCP. Список поддерживаемых форматов и ограничений см. в README.
- Stage C — задержка, статистика и график на основании API установленного ядра, Overview, боковая панель, Settings, иконки и диагностика.
- Stage D — маршрутизация, TUN/Mixed, привилегированный helper с Polkit и проверка восстановления сети в изоляции.
- Stage E — Connections, StatusNotifierItem, автозапуск, desktop entry и пользовательская установка.

## Phase 3 — Desktop integration

StatusNotifierItem, настраиваемое поведение закрытия окна и автозапуск, пользовательский IPC и CLI, упаковка Arch / Debian / Void. Проверить GNOME, Plasma, Niri и DWM, Wayland и X11, systemd и runit.

## Phase 4 — Appearance

Русский каталог переводов, доступность и визуальная полировка, пользовательские палитры, опциональный адаптер Chroma по фактическим форматам экспорта. Использовать пользовательский IPC для Fieldnote Shell.
