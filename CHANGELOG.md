# What's new

The section of a version becomes the description of its release on GitHub, which the client's "What's new" button opens.

## Unreleased

- Windows: started with the system into the tray, the client no longer opens an empty window if it was maximized the last time.
- Windows: the caret no longer sticks for up to half a second after a pause on computers with two graphics adapters. The client draws on the one the primary monitor is connected to.
- macOS: pictures embedded in an SVG are not read on macOS 27 either, where a small file could take gigabytes of memory.

## 0.2.3

Compared with the first client screen by screen and line by line; what had been lost on the way is back.

The pointer and text:

- The pointer is a hand again over an author's name and the time of a message, and over everything else that can be clicked. It hides while you type.
- A double click takes a word as the system does ("don't", "3,14"), and dragging on goes by words; a triple click takes a line. Page Up and Page Down work in long messages, and dragging past the edge keeps scrolling.
- Undo takes back typing and erasing in separate steps.
- Every input has the right-click menu, not only the message box.
- Alt+click puts one more caret in a message, and dragging with Alt selects a block.
- Cells copied from a table stay in rows. Ctrl+A after a click on a message selects that message.
- A click with the wheel opens a link in the browser. The menu of a picture inside a message is back.
- Mentions, channels and hashtags can be clicked in quotes and message previews too.
- After a dialog or the search is closed, typing goes to the message box again.

Pictures and files:

- A picture that didn't load because of the network is asked for again: after a second, after three, and once the connection is back.
- GIF, JPEG and SVG pictures are pasted as they are (Windows).
- A file dropped on a list or on a dialog is no longer attached to the open channel by accident.

Also:

- Words in headings can be slanted again.
- A refusal by the server shows its reason instead of "request failed" in more places. Lists the server refuses to continue are no longer asked for over and over.
- The wheel follows the system's "lines at a time", and a double click its speed. A right click on the title bar opens the window's menu (Windows).
- Ctrl+Shift+E closes the emoji picker and returns to the box it was opened from.
- Several channels picked in the sidebar are dragged together also right after a key press.
- macOS: Writing Tools are in the message box's right-click menu (macOS 15.2 and later with Apple Intelligence).
- Linux: no minimize and maximize buttons where the desktop doesn't support them.
- Android: the "Cut, Copy" menu stays at the text when the keyboard opens or closes, and Back closes that menu before anything else.
- Ctrl+X in a password field no longer erases what it can't copy.
- Search finds Vietnamese, Romanian, Greek, Armenian and Georgian words in any letter case.

## 0.2.2

The number on the icon, the notifications and a lost network:

- The number on the taskbar, tray and Dock icon follows every message and every reading at once. Before, it changed only when a channel was opened or the list was loaded again, so two computers could show different things: a dot here, a "1" there.
- What you read on another device disappears here too, in every team and in threads, also when it was read while this computer was asleep or offline. Its notification goes away as well, even one left from before a restart.
- What came while there was no connection brings its notifications once it is back, five at most.
- A client started into the tray, or by the phone's system, no longer marks the last open channel as read, and tells about new messages in it.
- What you read here without a network is told to the server once there is one, so other devices don't keep it unread.
- Started before the network is there (with the system, for example), the client connects by itself when it appears. Before, it stayed on the old counts until a restart.
- After sleep a dead connection is noticed within about 15 seconds. A phone connects again as soon as it has a network.
- Counts that didn't load are asked for again without a click on "Try again".
- The first direct message from somebody new brings a notification, and so does a channel you have just been added to in another team.
- Messages about who joined and left no longer make a channel unread.

Also:

- The video player's buttons speak Portuguese and Spanish.
- Android: a new version installs by itself only after the app has been off the screen for five minutes. Before, opening the notification shade or a system question was enough to start it.
- Android: if you answer "no" when the phone asks about an update, it isn't asked again; the update waits for the button.

## 0.2.0

The first release for everyone: Windows, Linux, macOS and Android.

- The client updates itself. On a computer a new version is downloaded and put in place in the background, and all that is left is to click "Restart". On a phone the first update asks for permission to install apps; later ones install while the app is in the background.
- The version and "Check for updates" are in Settings → Advanced.
- An Android app, with notifications over its own connection, without Google's services.
