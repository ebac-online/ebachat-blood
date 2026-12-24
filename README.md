# EBAChat на Blood

Перенос нативного клиента Mattermost `ebac-messenger` (Rust + GPUI) на язык [Blood](https://github.com/anomalyco/blood) 0.0.20, под Windows. Экран рисует свой слой поверх Direct3D 12 (`vendor/ui`), сервер и данные те же, что у оригинала.

## Запуск

`ebachat-blood.exe` в корне проекта; рядом с ним должна лежать папка `assets`. Живёт отдельно от Rust-клиента: своя сессия, свой кеш (`%LOCALAPPDATA%\ebachat-blood`), свой ярлык «EBAChat Blood», поэтому войти нужно один раз заново.

Вторая копия со своей сессией (ярлык и автозапуск не трогает):

```powershell
$env:EBACHAT_SESSION = "$PWD\.blood\test-session.json"; .\ebachat-blood.exe
```

## Сборка

Нужны Blood 0.0.20, clang 16+ и Windows SDK. В Git Bash:

```sh
. tools/env.sh                                  # Blood и clang в PATH
blood check                                     # проверка типов
blood test app/chat/composer.blood              # тесты одного файла
blood build --dev eb.main -o .blood/app.exe     # быстрая сборка
blood build eb.main -o ebachat-blood.exe        # релиз
```

## Устройство

| Папка | Что там |
|---|---|
| `app/gx` | слой интерфейса: стили как у GPUI, раскладка, текст, поля ввода, рисование |
| `app/core` | модель, JSON, Markdown, кеши, события сервера |
| `app/chat` | экраны, по файлу на модуль оригинала (`src/chat/*.rs`) |
| `app/native` | окно, сеть, видео, WebView2, трей и уведомления на C и C++ |
| `vendor/ui` | движок окна и текста Blood с правками, помеченными `ebachat patch` |
| `assets` | шрифты, значки, эмодзи, переводы, словари: из оригинала |

Намеренные упрощения помечены в коде словом `ponytail:` с описанием предела. Баги оригинала, найденные при переносе, — в `BUGS-ORIGINAL.md`.
