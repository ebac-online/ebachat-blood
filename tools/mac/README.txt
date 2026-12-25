EBAChat in Blood for the Mac: how to build and check it

1. You need macOS 13 or later and Apple's build tools. If you don't have them, run in Terminal:

       xcode-select --install

   Agree in the window that opens and wait until it is done. Neither the full Xcode nor Blood itself is needed.

2. Unpack the archive and run in Terminal (with your own path):

       cd ~/Downloads/ebachat-mac
       bash build.sh

   The first time takes a few minutes, later ones less. The script builds EBAChat.app for Apple Silicon and Intel at once, checks
   it without windows or sound, and says at the end where the report is. It needs no internet and installs nothing into the
   system: everything stays in this folder.

3. Send back ebachat-report.zip from the same folder, even if all went well. It has the system's version and the Mac's model, the
   compiler's output, the results of the checks and pictures of the window with made-up messages. Your own messages and token are
   not in it.

4. If EBAChat.app was built, open it and sign in as usual. The checks don't see a live screen, so please look for yourself:

   - text is sharp, scrolling on the trackpad is smooth, the window doesn't flicker while you drag its edge;
   - typing in your language, emoji with Ctrl+Cmd+Space, a long press on a letter, Cmd+C / Cmd+V, pasting a picture and a file;
   - dropping a file into the window and saving an attachment;
   - a notification about a new message: the system asks for permission, and a click on it opens the right channel;
   - the number of unread messages on the Dock icon; the red button hides the window, a click in the Dock brings it back, Cmd+Q quits;
   - video: it plays, has sound, goes to full screen and back;
   - System Console in the profile menu, if you are an admin: it opens in place of the chat, you can click and type in it, and Back
     returns to the chat;
   - the dark theme, full screen, and a second monitor if you have one.

   If something is wrong, describe it or send a screenshot.

A newer archive can be unpacked over this folder: the FFmpeg you built stays, so the second time is faster.

On another Mac an app without Apple's signature doesn't open at first. On macOS 15 and later: System Settings, Privacy & Security,
"Open Anyway"; before that, a right click and "Open". Or in Terminal: xattr -dr com.apple.quarantine /path/to/EBAChat.app
