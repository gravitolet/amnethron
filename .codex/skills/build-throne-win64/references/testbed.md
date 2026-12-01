# Стенд: ноутбук THEROMNOUT

Часть навыка `build-throne-win64`. Уровень: project. Найдено 2026-12-01 при проверке 0.1.18.

## Доступ

- `ssh -i %USERPROFILE%\.ssh\amnethron_testbed_ed25519 therom@192.168.1.59`, вход только по ключу, оболочка — Windows PowerShell 5.1.
- Пользователь `therom` залогинен на консоли (сеанс 1). Без входа в Windows окно Throne не открыть.

## Установка

- `ThroneSetup-<версия>.exe /S` из SSH ставит «только для меня» в `%LOCALAPPDATA%\Throne`; данные и журнал — рядом с `Throne.exe` (`logs\throne.log`).
- При первом запуске брандмауэр спрашивает разрешение для `Throne.exe`: разрешить для частных сетей.

## Управление окном без экрана

- Из SSH GUI в сеанс 1 не попадает. Запуск Throne — задача планировщика `AmneThronTest-Throne` (Principal `therom`, LogonType Interactive), `Start-ScheduledTask`.
- Действия в окне — PowerShell-скрипт, запущенный временной задачей того же вида: элементы ищет UI Automation (`System.Windows.Automation`: имя, AutomationId, `ValuePattern` для ввода), клики по меню и спискам — `SetCursorPos` + `mouse_event`.
- Меню и выпадающие списки закрываются, когда скрипт завершается: правый клик и выбор пункта — в одном скрипте.
- Проверка глазами — скриншот `CopyFromScreen` из задачи в сеансе, копия на этот комп через `scp`, просмотр через Read. Скриншот с введённой ссылкой подписки удалить сразу.
- Новая подписка: правый клик по вкладке группы → «Добавить новую группу», тип «Подписка», URL через `ValuePattern` → OK → «Обновить подписку». После обновления групповой тест новых профилей стартует сам (режим по умолчанию FULL).

## После работы

- Временные скрипты и их задачи удалить; `AmneThronTest-Throne` и установленный Throne оставить.
- Ссылку подписки не записывать ни в репозиторий, ни в файлы на этом компе.

## Сборка на стенде

Настроено 2026-12-02: на ноутбуке собирается staging `D:\Projects\Git\AmneThron\deployment\windows-amd64` (Throne.exe 0.1.18 + ThroneCore.exe из исходников). Тот же путь, что на компе владельца, скрипты навыка работают без правок, кроме параметра `-VsRoot`.

**Что где стоит**
- Репозиторий: `D:\Projects\Git\AmneThron`, клон `https://github.com/gravitolet/amnethron.git`, ветка `dev`. Код сюда попадает только через `git pull` (или копированием файлов); незакоммиченные правки с этого компа сами не появятся.
- VS 2022 Community 17.13.6 (MSVC 14.43, Windows SDK 22621, CMake, Ninja) была и осталась как есть. Её MSVC 14.43 собрать Throne не может: статический Qt 6.11.1 собран MSVC 14.44, линковка падает на `__std_find_first_of_trivial_pos_2`. В каталоге 17.13 компонента 14.44 нет (`Cannot find package ... VC.14.44`), поэтому рядом поставлены Build Tools 17.14: `D:\BuildTools` (MSVC 14.44.35207 + CMake/Ninja), поставщик `vs_BuildTools.exe` в `D:\AmneThronTest\dl`. После установки код возврата 3010 (нужна перезагрузка) — собирать это не мешает, ноутбук не перезагружали.
- Qt: каталог называется `.qt\6.10.1\msvc2022_64` (так жёстко прописано в скриптах), но внутри статический Qt 6.11.1 из `throneproj/buildqt` (`Qt_6.11.1_x64.7z`), как у владельца. OpenSSL — `throneproj/env_windows_legacy`, `openssl_x64.7z` в `.tools\openssl-x64\openssl`.
- `.tools`: Go 1.26.4 (dl.google.com), protoc 35.0, protoc-gen-go v1.36.11 и protoc-gen-go-grpc v1.6.2 (`go install` с `GOBIN=.tools\gobin`), `gomodcache`/`gocache`. Версии те же, что у владельца. Архивы — `D:\AmneThronTest\dl`.
- Скрипты стенда: `D:\AmneThronTest\scripts` (`launch.ps1`, `tail.ps1`, `thr-job.ps1`, `core-job.ps1`, `seed-stage.ps1`, `setup-env.ps1`); логи — `D:\AmneThronTest\buildlogs\<имя>.log`.
- Каталог сборки Throne — `%LOCALAPPDATA%\CodexBuild\AmneThron-win64`, ядра — `%LOCALAPPDATA%\CodexBuild\ThroneCore-win64`.

**Staging с нуля**
- Список `AMNETHRON_WINDOWS_RUNTIME_FILES` в `CMakeLists.txt` остался от эпохи динамического Qt; в архиве апстрима 1.3.2 (`Throne-1.3.2-windows64.zip`) есть только `Throne.exe`, `ThroneCore.exe`, `libcronet.dll`, `updater.exe`. Если `ThroneCore.exe` в staging есть, POST_BUILD копирует весь список и падает на отсутствующих файлах. `seed-stage.ps1` кладёт `updater.exe`, `libcronet.dll`, `ThroneCore.exe` из архива апстрима, настоящие `msvcp140*`/`vcruntime140*`/`concrt140`/`vccorlib140` из VS redist, `D3Dcompiler_47.dll` из System32 и пустые файлы-заглушки `Core.exe`, `icuuc.dll`, `opengl32sw.dll`, `Qt6{Core,Gui,Network,Svg,Widgets}.dll` (Throne.exe статический, они не загружаются; `Core.exe` в коде не используется). Заглушки нулевого размера — не ошибка; `robocopy /MIR` с этого компа заменит их настоящими.
- Из `seed-stage.ps1` ThroneCore.exe апстрима потом заменяется собранным.

**Команды (запуск отвязанный: процессы, запущенные из SSH-сеанса, умирают вместе с ним, поэтому через `Win32_Process.Create`)**
- Staging: `ssh -i %USERPROFILE%\.ssh\amnethron_testbed_ed25519 therom@192.168.1.59 "powershell -NoProfile -ExecutionPolicy Bypass -File D:\AmneThronTest\scripts\launch.ps1 -Script D:\AmneThronTest\scripts\thr-job.ps1 -Name throne"` (внутри: `build-win64.ps1 -Parallel 3 -VsRoot 'D:\BuildTools'`). Ждать строки `THRONE DONE` или `THRONE FAILED` в `D:\AmneThronTest\buildlogs\throne.log` (`tail.ps1 -Name throne -N 20`). Для `-Clean` или `-ValidateOnly` отредактировать строку в `thr-job.ps1`.
- Ядро: то же с `core-job.ps1` (`-Name core`): `build-core-win64.ps1`, затем копирует `ThroneCore.exe` и `libcronet.dll` в staging. Staging после смены ядра пересобирать не нужно.
- Правки скрипта навыка с этого компа: `scp` файла в `D:/Projects/Git/AmneThron/...` на ноутбуке (после коммита и `git pull` лишнее).

**Сколько длится** (i3-2350M, 2 ядра/4 потока, 8 ГБ; `-Parallel 3`)
- Ядро Go с нуля: 15 мин вместе со скачиванием модулей. `ThroneCore.exe` 82 300 928 байт, как у владельца.
- Throne с нуля (163 шага ninja): 50 мин. Throne.exe 57,5 МБ, версия ресурса 0.1.18.0.
- Установка Build Tools: около 4 мин.

**Грабли**
- Не использовать для сборки MSVC Community 14.43: см. выше, нужен `-VsRoot 'D:\BuildTools'`. Смена набора инструментов ломает кэш CMake: сборку при этом делать с `-Clean` (полная пересборка).
- `curl.exe`/`go` пишут прогресс в stderr: при запуске скриптов навыка ошибок это не даёт (скрипты уже учитывают), но свои обёртки писать с `ErrorActionPreference = 'Continue'`.
- Путь с обратными слэшами в строке внутри `ssh ... "..."` теряется — любые не тривиальные команды класть в `.ps1`, копировать `scp` и запускать `-File`.
- `setup.exe modify` инсталлятора VS не знает `--wait` (код 87); у `vs_BuildTools.exe` он есть.
- Собранный Throne не запускался и не проверялся, задача `AmneThronTest-Throne` и установленный Throne 0.1.18 не тронуты.
