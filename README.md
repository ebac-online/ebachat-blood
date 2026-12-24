# EBAChat на Blood

Перенос нативного клиента Mattermost `ebac-messenger` (Rust + GPUI) на язык [Blood](https://github.com/anomalyco/blood) 0.0.22, под Windows, Linux, macOS и Android. Экран рисует свой слой поверх Direct3D 12, Vulkan, Metal или OpenGL ES (`vendor/ui`), сервер и данные те же, что у оригинала. Сверено с его `main` по `f5154e8` (24.12.2026) и с запросами на слияние, которые тогда ещё не влили: !184, !201, !218, !228.

## Запуск

Клиент — один файл: `ebachat-blood.exe` под Windows, `ebachat-blood` под Linux, приложение `EBAChat.app` на маке, `ebachat-blood.apk` на телефоне. Шрифты, значки, переводы, звуки, декодеры и словари лежат внутри него, рядом ничего не нужно, докачивать тоже. Чьи это работы и на каких условиях, покажет `ebachat-blood --licenses`.

Живёт отдельно от Rust-клиента: своя сессия, свой кеш (`%LOCALAPPDATA%\ebachat-blood`), свой ярлык «EBAChat Blood», поэтому войти нужно один раз заново.

Вторая копия со своей сессией (ярлык и автозапуск не трогает):

```powershell
$env:EBACHAT_SESSION = "$PWD\.blood\test-session.json"; .\ebachat-blood.exe
```

### Linux

Положить `ebachat-blood` куда угодно, разрешить ему запуск (`chmod +x ebachat-blood`) и запустить; ярлык в меню программ он создаст сам. Работает под Wayland и X11, x86-64, glibc 2.35 и новее (Ubuntu 22.04, Debian 12, Fedora 36). Сессия лежит в `~/.ebachat-blood.json`, кеш в `~/.cache/ebachat-blood`.

От системы нужны драйвер Vulkan и библиотеки, которые есть в любом GNOME или KDE: GLib, GdkPixbuf, librsvg, Cairo, HarfBuzz, FreeType, Fontconfig, libcurl, xkbcommon, Wayland, XCB; для звука libpulse-simple (её понимает и PipeWire) или ALSA.

### macOS

`EBAChat.app` одно на Apple Silicon и Intel, macOS 13 и новее. Подписи Apple у него нет, поэтому на чужом маке первый запуск — правой кнопкой, «Открыть». Сессия лежит в `~/.ebachat-blood.json`, кеш в `~/Library/Caches/ebachat-blood`. Красная кнопка прячет окно, клик в Dock возвращает его, Cmd+Q выходит.

Проверено на Intel-маке с macOS 13.7; на Apple Silicon ещё не запускалась.

### Android

`ebachat-blood.apk` (5,4 МБ) ставится из файла, если разрешить установку из этого источника. Нужны Android 8 и новее и 64-битный процессор ARM: под 32-битные Blood не собирает. Все данные лежат внутри приложения и пропадают вместе с ним.

Сообщения приходят по своему соединению, без серверов Google: пока выполнен вход, в шторке висит тихая строка «Connected to …». Соединение остаётся, когда приложение смахнули из списка недавних, и поднимается само после перезагрузки телефона. Прошивки, которые сами закрывают фоновые программы (Xiaomi, Huawei), надо попросить этого не делать: в настройках батареи для EBAChat выбрать «Без ограничений».

Палец вместо мыши: долгое нажатие — меню сообщения, канала, ветки или выделение текста; смахивание — соседний файл в просмотре; два пальца — масштаб картинки и PDF; «Назад» закрывает верхнее, что открыто. Повёрнутый набок экран показывает список каналов рядом с чатом. Чего на телефоне нет: отдельных окон, трея, автозапуска, подсказок с клавишами, проверки правописания (это дело экранной клавиатуры).

Проверено в эмуляторе Android 16; на живом телефоне ещё не запускалось.

### Что чем сделано

| | Windows | Linux | macOS | Android |
|---|---|---|---|---|
| Кадр на карточке видео | FFmpeg внутри | тот же FFmpeg внутри | тот же FFmpeg внутри | MediaMetadataRetriever, часть Android |
| Видео и звук в окне | WebView2, часть Windows 11 | свой плеер на том же FFmpeg | WebKit, часть macOS | VideoView на весь экран, часть Android |
| PDF | Windows.Data.Pdf, часть Windows | PDFium внутри | PDFKit, часть macOS | PdfRenderer, часть Android |
| Правописание | словари Windows | Hunspell и словари внутри: русский, английский, португальский, испанский | словари macOS | экранная клавиатура |
| Токен | диспетчер учётных данных | связка ключей (Secret Service); если её нет, файл сессии, закрытый от других | файл сессии, закрытый от других, как у оригинала | файл сессии внутри приложения, в резервные копии не попадает |
| HTML-файлы | WebView2 | кодом, как у оригинала под Linux | WebKit | кодом |
| System Console и Integrations | в окне вместо чата, WebView2 | в браузере | в окне вместо чата, WebKit | в браузере |

На маке и Linux файл для плеера читается наперёд (`app/native/unix/ahead.c`): плеер просит его маленькими кусками, и поход на сервер за каждым остановил бы картинку. Кадр на карточке и плеер под Linux понимают H.264, HEVC, VP8 и VP9 в MP4, MOV, MKV и WebM. Остальное под Linux открывается в системном плеере. Значку в трее под GNOME нужно расширение AppIndicator.

## Сборка

Нужны Blood 0.0.22, clang 16+ и Windows SDK. В Git Bash:

```sh
. tools/env.sh                                  # Blood и clang в PATH
blood check                                     # проверка типов
blood test app/chat/composer.blood              # тесты одного файла
blood build --dev eb.main -o .blood/app.exe     # быстрая сборка
bash tools/release.sh windows                   # релиз одним файлом: dist/ebachat-blood.exe
```

Сборка без `tools/release.sh` берёт файлы из папки `assets` текущей папки, поэтому запускать её надо из корня проекта. Релиз дописывает их к программе сжатыми (`tools/pack.py`, нужен Python 3; `app/native/pack.c` их достаёт).

Linux-версия собирается тут же, на Windows: заголовки и библиотеки берутся из образа Docker (Debian 12), который первая сборка сделает сама.

```sh
bash tools/build-linux.sh --dev eb.main -o .blood/linux/ebachat-blood   # быстрая сборка
bash tools/release.sh linux                                             # релиз одним файлом: dist/ebachat-blood
bash tools/linux-check/run.sh                                           # проверка системного слоя в контейнере
```

На самом Linux вместо `tools/clang-linux.c` нужна обёртка `clang` с флагами `pkg-config --cflags gio-unix-2.0 gdk-pixbuf-2.0 librsvg-2.0 cairo harfbuzz freetype2`, указанная в `BLOOD_CC`: пакету Blood нельзя ссылаться на папки вне себя.

Версия для мака собирается в два приёма. Здесь, на Windows, компилируется всё на Blood под оба процессора и складывается в архив с исходниками системной части:

```sh
bash tools/mac/check.sh        # проверка типов системной части без мака
bash tools/build-mac.sh        # dist/ebachat-mac.zip
```

На маке архив распаковывают и запускают `bash build.sh`: нужны только инструменты командной строки Xcode, Blood там не нужен. Скрипт собирает `EBAChat.app`, проверяет его без окон и звука и складывает отчёт в `ebachat-report.zip`; подробности в `ПРОЧТИ.txt` внутри архива. Сборки Blood под разные системы запускать по очереди: новая вытесняет ту, что уже идёт.

APK собирается здесь же, секунд за двадцать, без Gradle и чужих библиотек: нужны Android SDK (`ANDROID_HOME`: платформа, build-tools, NDK) и Java из Android Studio.

```sh
bash tools/release.sh android   # dist/ebachat-blood.apk
```

Подписан он отладочным ключом этого компьютера. Для раздачи людям нужен свой ключ, один навсегда: обновление с другой подписью поверх не ставится. Путь к нему кладут в `EBACHAT_KEYSTORE`, пароль в `EBACHAT_KEYSTORE_PASS`.

Чужие библиотеки уже собраны и лежат в репозитории: `app/native/film.lib`, `assets/linux`, `assets/spell`. `bash tools/libs.sh` скачивает исходники FFmpeg, Hunspell, PDFium и словари по контрольным суммам и собирает их заново; это нужно для новой версии или после правки `app/native/film.c`.

## Устройство

| Папка | Что там |
|---|---|
| `app/gx` | слой интерфейса: стили как у GPUI, раскладка, текст, поля ввода, рисование |
| `app/core` | модель, JSON, Markdown, кеши, события сервера |
| `app/chat` | экраны, по файлу на модуль оригинала (`src/chat/*.rs`) |
| `app/native` | окно, сеть, видео, WebView2, трей и уведомления на C и C++; `linux`, `mac` и `android` — то же для других систем, `unix` — общее у них |
| `vendor/ui` | движок окна и текста Blood с правками, помеченными `ebachat patch` |
| `assets` | шрифты, значки, эмодзи, переводы, словари: из оригинала |

Намеренные упрощения помечены в коде словом `ponytail:` с описанием предела. Баги оригинала, найденные при переносе, — в `BUGS-ORIGINAL.md`.
