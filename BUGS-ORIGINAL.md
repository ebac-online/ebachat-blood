# Bugs of `ebac-messenger` found during the port to Blood

All of them are fixed in the port, except for the last section. Nothing was changed in `ebac-messenger` itself.

"(code)" marks a conclusion drawn from reading the code and not reproduced live. The rest can be seen in the running app.

## Crashes and hangs

1. **One message crashes the client of everyone who opens the channel.** About 400 or more `*` (or `_`), a letter and as many of the same signs after it, some 800 characters in all: stack overflow, `0xC00000FD`. If that channel was the last one open, the client also crashes at every later start. The check `markdown_too_deep` (gpui-base, `src/text/format/markdown.rs`) counts the nesting of quotes and lists, but not of emphasis. 300 signs still pass.
2. **One message hangs the client.** A ` ```javascript ` block with `''*/</ /*` inside sends the highlighter (syntect) into an endless loop on the interface thread.

## Lost data and wrong actions

3. Settings: Full Name, Username, Nickname and Position open empty, and Save erases the previous value.
4. Typing over an open file goes into the message box beneath it, and Enter would send it unseen (`preview.rs` does not take the focus). Enter was not pressed in the original.
5. An old local draft overwrites a newer one from another device (`composer.rs`, `load_drafts`) (code).
6. If the search for a person to invite is cut off by the network, what was typed becomes an invitation by email (`invite.rs:242`) (code).
7. A team's domain typed without a separator does not bring up the Save panel and is lost on closing (`team_settings.rs:244`).
8. Files uploaded together are ordered by when their upload ended, not by how they were picked (`composer.rs`, `start_upload`). A draft's files come in the server's random order (`load_drafts`).
9. Inviting somebody who is already in the team answers "added": the server gives non-admins `delete_at: -1` (`api.rs:2145`).
10. A link or HTML pasted above a quote goes into the main field instead of to the cursor (`composer.rs`, `smart_paste`) (code).
11. Join requests: an error about an old request shows in another channel's queue, and a late answer replaces the current queue (`join_requests.rs:222`) (code).

## Does not work, or works wrong

12. A channel with unread messages opens with the new ones out of sight if a long message, already folded under "Show more", stands before them (`view.rs`, `unread_jump`: the whole previous row is put at the top). The same goes for "Jump to new messages" and "new replies".
13. A menu taller than the window does not scroll: in the list of channels everything after the 26th is out of reach (`overlay.rs`).
14. A mouse selection vanishes as soon as its start leaves the screen, so a long conversation can't be selected.
15. Interactive dialogs: the drop-down lists of people and channels (`data_source`) are empty (`interactive.rs` ~435).
16. An image `![x](address)` the server has not measured is not loaded, and words stand in its place (`post_view.rs` only asks `metadata.images`).
17. The button that hides a YouTube video never appears (`link_preview.rs` ~326).
18. Esc does nothing while the right panel is expanded.
19. After following a link to a message there is no "Jump to recents" until the wheel is turned.
20. Ctrl+K over an open file opens the channel search beneath it (`view.rs`, `overlay.rs`).
21. An archived channel opened through Find Channels has no name and has an ordinary message box (`pickers.rs`, `open_team_channel`). Such channels have no name in Threads either, and an archived one has a reply box.
22. Browse channels: "Discoverable private channels" and "My pending requests" can be empty although there are channels. A hidden private channel shows "0" members, and a refusal from the server takes away the counts of neighbouring rows (`browse.rs`).
23. Statuses that changed while offline, and one's own at the start, are wrong for up to a minute: nobody asks for them after connecting (`ws.rs`). An older answer from the server overwrites a fresh status from the socket (`ws.rs:223`).
24. Leaving a full-screen video throws the feed to the very bottom (`web_player.rs`).
25. The first click after scrolling a list is lost.
26. The wheel scrolls all nested areas at once (`paint_scroll_listener` in GPUI; visible in Forward in a low window).
27. A right click on an image in a link preview or an attachment opens the message's menu instead of the image's (`link_preview.rs` ~150, `post_view.rs` 1943).
28. A click beside a large image in the viewer does not close it (`preview.rs`).
29. A click inside the message box's frame but off the line removes the cursor. A click just above the first line puts it at the beginning.
30. The eye button on the sign-in page takes the cursor out of the password field.
31. A site that is not Mattermost answers "Couldn't reach the server…" at sign-in (`login.rs`).
32. `#ABC` pasted into a theme colour field becomes `##ABC` and is not accepted (`custom_theme.rs`, `typed_hex`).
33. The first Esc after creating a token does nothing. A token description with tags leaves a stray `</b>` in the question (`account_access.rs`).
34. Team name: the error stays while a new one is being typed. Next is enabled for a name of spaces alone (`create_team.rs:124`) (the second is from the code).
35. Team members: "0 - 0 members of 0 total" while loading, and an empty page after removing the last person on it (`team_members.rs`) (code).
36. The line "unarchived the channel" may be missing until the channel is opened again (`channel_settings.rs`).
37. Video covers exist for H.264 only (the port has this limit on Linux), their colours are shifted, and for videos a phone shot upright the frame lies on its side (the last is from the code, `video_poster.rs`).
38. A pasted quote with paragraphs gets several `>` lines between them (`paste.rs`).
39. A code block that begins on a list marker's line (`` - ``` ``) shows its closing backticks as text.
40. An attached GIF stands still in the viewer.
41. In a field with wrapped lines, a letter typed after End lands at the start of the next visible line.
42. A mention, hashtag or channel right after `!` disappears from the message: "Thanks!@vera" turns into an image. After a backslash the raw link `[@vera](mm:user/vera)` is seen.
43. A double click on a link in a message also opens the thread.
44. Dragging the edge of the channel list can also select text in the feed.
45. In file search results a channel that is not loaded has an empty name (`file_results.rs`).

## Looks

46. A tab in text and code has no width: code loses its indentation.
47. The emoji characters `1️⃣`, `©️` and `®️` show as broken letters: the table expects `0031-…`, while `hex_of` in `markup.rs` gives `31-…`.
48. `:smile:` in a channel header does not turn into a picture.
49. The selection highlight breaks around code, emoji and line wraps.
50. A hashtag that was searched for is not highlighted in the results.
51. In a window of medium width the search field runs under the buttons on the right: 228 px are left for them, and they take 319 (`search_bar.rs`).
52. Tooltips stay over the menus, dialogs and panels a click has opened. A link's address hangs in the corner after a click on it.
53. The cross on a quote's card in the message box lies under the preview's eye.
54. The caption above code in the viewer is dark on dark (`preview.rs`). An HTML page on white has a dark scrollbar (`html_view.rs`).
55. "Not all results from … are shown" is cut off at the panel's edge. The notice about a private channel in Forward runs out of its frame (`modals.rs`).
56. The "Jump" button is a 28 px square, and the words of other languages run over their neighbours (`post_view.rs` ~1822).
57. The calendar is cut off in a low window (`date_time.rs`, `custom_status.rs`).
58. The whole settings dialog shifts by 7 px when the tab changes, and a new tab opens scrolled like the old one.
59. Interactive dialogs: text fields have double padding, 54 px next to 40 px (`interactive.rs` ~601).
60. The bottom border of a focused field is thicker than the others.
61. A channel being dragged is drawn in the system font instead of Open Sans.
62. New direct message: full names should be paler, but the colour is lost (`dm_dialog.rs`).
63. A thread preview with an unbreakable link has an empty second line.
64. Find Channels: the heading "Unread" stands above an empty group (`pickers.rs` ~1072).
65. Long channel names with emoji are cut wrongly in two places.
66. The hue strip of the colour picker has square corners instead of the rounded ones it was given.
67. With the interface at 110 % a table column lacks a quarter of a pixel, and "Right" breaks into "Righ" and "t" (`measure_table_columns` takes the padding for 26 px, while on the screen it is rounded up; besides, the widths of the previous zoom are kept).
68. Under the mouse only a piece of a link is underlined, not all of it.
69. Two rejected link definitions on neighbouring lines are glued into one line.
70. An HTML page without a background of its own has white text (`html_view.rs`).
71. The description in a link preview is cut after two lines without "…", sometimes in the middle of a word.
72. A file card with a long name runs out of a narrow panel, and its Download button is out of sight.
73. A colour picker or an open list in Settings lies over the question "Discard Changes?".
74. Animated emoji stand still on the Custom Emoji page.
75. An emoji newer than the system's fallback font (🫩) is an empty gap in the message.
76. Several emoji in a row without spaces ("⭐✅☕") stand in a column, one per line (code).

## Translation

77. Dates in search and files are always in English (`rhs.rs:1152`, `file_results.rs:426`, `post_view.rs:929`).
78. 20 of the client's own strings have no Russian translation: they are missing from `OWN` in `scripts/i18n.py`.
79. Saved and Pinned say "1 results", and always in English (`rhs.rs:716`).

## The badge and the notifications

By the code; the port had taken all of them over, and there they showed live (`tools/news-check.py`).

80. A mention or a thread read on another device in a team that is not open keeps its number in the team bar and on the badge until a restart (`ws.rs`, "multiple_channels_viewed"; `threads.rs`, "thread_read_changed").
81. A thread in a direct message, read by a client with another team open, stays unread: the event names that team and is ignored.
82. After a reconnect the counts of the other teams are not loaded again (`resync`), and a load that fails is not repeated.
83. Started before the network is there, the client gives up after the first requests and never connects; "Try again" does not help (`chat.rs`, `bootstrap`).
84. A channel or a thread read without a network is never reported to the server: it stays unread on other devices.
85. The other way round, a channel that only looks read here stays so, whatever the server counts.
86. A notification left from the last run stays after its message has been read elsewhere. So does one from another team, read there while this client had no connection.
87. The first direct message from somebody new brings no notification: its channel is not loaded yet. Neither does a channel of another team joined since the start (`ws.rs`, `notify_desktop`).
88. Messages about who joined and left count as unread until the next load, though the server does not count them.
89. What came while there was no connection never brings a notification, only a number.

## Seen once, could not be repeated

90. Ctrl+Alt+P did not turn the preview off.
91. Enter pressed right after typing added a line instead of sending.

## The same in the port as in the original

92. Arabic and Hebrew are drawn left to right, so words read backwards: the text engine has no bidi.
93. The scrollbar's thumb does not get lighter under the mouse, although the theme has a colour for it (`scrollbar_thumb_hover` in `theme.rs` does not reach the component).
