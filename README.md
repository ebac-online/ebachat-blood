# EBAChat на Blood

Перенос нативного клиента Mattermost `ebac-messenger` (Rust + GPUI) на язык [Blood](https://github.com/anomalyco/blood) 0.0.22, под Windows, Linux, macOS и Android. Экран рисует свой слой поверх Direct3D 12, Vulkan, Metal или OpenGL ES (`vendor/ui`), сервер и данные те же, что у оригинала. Сверено с его `main` по `f5154e8` (24.12.2026) и с запросами на слияние, которые тогда ещё не влили: !184, !201, !218, !228.

## Скачать

| | |
|---|---|
| Windows 10 и 11 | [ebachat-blood-windows.exe](https://github.com/ebac-online/ebachat-blood/releases/latest/download/ebachat-blood-windows.exe) |
| macOS 13 и новее, Apple Silicon и Intel | [ebachat-blood-mac.zip](https://github.com/ebac-online/ebachat-blood/releases/latest/download/ebachat-blood-mac.zip) |
| Linux, x86-64 | [ebachat-blood-linux](https://github.com/ebac-online/ebachat-blood/releases/latest/download/ebachat-blood-linux) |
| Android 8 и новее, ARM64 | [ebachat-blood-android.apk](https://github.com/ebac-online/ebachat-blood/releases/latest/download/ebachat-blood-android.apk) |

Что нового в каждой версии — в [CHANGELOG.md](CHANGELOG.md) и на [странице релизов](https://github.com/ebac-online/ebachat-blood/releases).

## Обновления

Клиент проверяет релизы сам: через 15 секунд после запуска и потом каждые шесть часов. Скачанное он ставит на место своего файла и показывает полоску «Перезапустить»; на телефоне — «Обновить», а после первого раза новая версия встаёт сама, когда приложение не на экране уже пять минут (Android 12 и новее). Play Защита может при этом спросить о незнакомом файле; ответ «нет» оставляет обновление за кнопкой. Если программа лежит там, куда ей нельзя писать, полоска предложит скачать новую версию руками. Проверить сразу: Настройки → Дополнительно → «Проверить обновления». Выключить: переменная `EBACHAT_UPDATE=off`.

Ставится только то, что подписано ключом релизов: в `latest.txt` каждого релиза лежат размеры и суммы SHA-256 всех файлов и подпись Ed25519, открытая половина ключа зашита в клиент (`app/chat/updates.blood`). APK вдобавок подписан своим ключом, его проверяет сам Android.

## Запуск

Клиент — один файл: под Windows и Linux это сама программа, на маке приложение `EBAChat.app`, на телефоне APK. Шрифты, значки, переводы, звуки, декодеры и словари лежат внутри него, рядом ничего не нужно, докачивать тоже. Чьи это работы и на каких условиях, покажет `ebachat-blood --licenses`.

Живёт отдельно от Rust-клиента: своя сессия, свой кеш (`%LOCALAPPDATA%\ebachat-blood`), свой ярлык «EBAChat Blood», поэтому войти нужно один раз заново.

### Windows

Подписи Microsoft у программы нет, поэтому при первом запуске SmartScreen скажет «Система Windows защитила ваш компьютер»: «Подробнее» → «Выполнить в любом случае». Положить её лучше в свою папку, а не в `Program Files`, иначе она не сможет обновляться сама.

Вторая копия со своей сессией (ярлык и автозапуск не трогает, обновлений не ищет):

```powershell
$env:EBACHAT_SESSION = "$PWD\test-session.json"; .\ebachat-blood-windows.exe
```

### Linux

Положить `ebachat-blood-linux` в свою папку, разрешить ему запуск (`chmod +x ebachat-blood-linux`) и запустить; ярлык в меню программ он создаст сам. Работает под Wayland и X11, x86-64, glibc 2.35 и новее (Ubuntu 22.04, Debian 12, Fedora 36). Сессия лежит в `~/.ebachat-blood.json`, кеш в `~/.cache/ebachat-blood`.

От системы нужны драйвер Vulkan и библиотеки, которые есть в любом GNOME или KDE: GLib, GdkPixbuf, librsvg, Cairo, HarfBuzz, FreeType, Fontconfig, libcurl, xkbcommon, Wayland, XCB; для звука libpulse-simple (её понимает и PipeWire) или ALSA.

### macOS

`EBAChat.app` одно на Apple Silicon и Intel, macOS 13 и новее. Перенести его в «Программы»: из «Загрузок» он работает, но обновиться сам не может. Подписи Apple у него нет, поэтому первый запуск система остановит: «Системные настройки» → «Конфиденциальность и безопасность» → «Всё равно открыть» (до macOS 15 хватает правой кнопки и «Открыть»). Сессия лежит в `~/.ebachat-blood.json`, кеш в `~/Library/Caches/ebachat-blood`. Красная кнопка прячет окно, клик в Dock возвращает его, Cmd+Q выходит.

Проверено на Intel-маке с macOS 13.7; на Apple Silicon каждая сборка запускается и проверяется на GitHub (macOS 15).

### Android

`ebachat-blood-android.apk` (5,5 МБ) ставится из файла, если разрешить установку из этого источника; Play Защита может предложить проверить незнакомое приложение. Нужны Android 8 и новее и 64-битный процессор ARM: под 32-битные Blood не собирает. Все данные лежат внутри приложения и пропадают вместе с ним.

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
blood pkg fetch                                 # один раз: закреплённый в package.lock пакет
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

Подписан он отладочным ключом этого компьютера и поверх релиза не встанет: у того свой ключ. Другой ключ для сборки: путь в `EBACHAT_KEYSTORE`, пароль в `EBACHAT_KEYSTORE_PASS`.

Чужие библиотеки уже собраны и лежат в репозитории: `app/native/film.lib`, `assets/linux`, `assets/spell`. `bash tools/libs.sh` скачивает исходники FFmpeg, Hunspell, PDFium и словари по контрольным суммам и собирает их заново; это нужно для новой версии или после правки `app/native/film.c`.

## Релиз

Описать новое в `CHANGELOG.md` под заголовком с номером, закоммитить и выполнить

```sh
bash tools/publish.sh 0.3.0
```

Он запишет номер в программу, поставит метку `v0.3.0` и отправит её на GitHub. Там `.github/workflows/build.yml` соберёт и проверит клиенты всех систем, подпишет их (`tools/sign.sh`), даст прежней версии обновиться на новую под Windows, Linux и macOS (`tools/update-check.sh`) и только тогда опубликует. Занимает это около получаса. То же без подписи и публикации идёт на каждую отправку в `main` и на каждый запрос на слияние; собранное лежит в артефактах сборки.

Ключи лежат в секретах окружения `release`, доступных только меткам `v*`: `UPDATE_KEY` подписывает список обновлений, `ANDROID_KEYSTORE` с `ANDROID_KEYSTORE_PASS` — APK. Терять их нельзя: установленные клиенты не примут обновление, подписанное другими.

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
