---
title: winmore
description: less is more.  but also, more is more.  A window for reading, marking up and arguing about text, with the keys of more and the modes of vi
---

<div align="center">

# winmore

*less is more.  but also, more is more.*

**A window for reading, marking up and arguing about text, with the keys of `more` and the modes of `vi`.**<br>
The window is small, chromeless and **keyboard driven**: the paging of **more**, the cursor and modes of **vi**, and a command line so that a script, a shell or an AI assistant can drive it. It can show you a file, ask you questions, and lay a list of proposed changes in front of you one at a time to accept, drop or argue with. It works the same over **ssh**: the file and the model stay on the server, the window opens on your desktop.

[![License: GPL v3](https://img.shields.io/badge/license-GPLv3%2B-blue.svg)](https://github.com/moebiusV/winmore/blob/main/COPYING)
![Window](https://img.shields.io/badge/window-Chrome%20%7C%20Edge%20%7C%20any%20Chromium-0078d4)
![Host](https://img.shields.io/badge/host-Linux%20%7C%20WSL2-orange)

<img src="img/review.png" alt="winmore reviewing three proposed changes: the changes are underlined in blue in the text, and the pane below shows the replacement, with the changed words picked out, and why" width="700">

</div>

winmore (called winless until December 2026) is **three small pieces**:

| | what it is | where it runs |
|---|---|---|
| **`winmore`** | the server and the command line: holds the text, the undo, the notes; one server per window | wherever the file is: this machine, or a host over ssh |
| **`viewer.html`** | the page: draws the text and takes the keys; plain HTML and JavaScript | a chromeless browser window on your desktop (under WSL, on the Windows desktop) |
| **`sshw`** | `ssh` that carries the window home: a shell on a host whose `winmore open` shows its window on your desktop | your desktop |

<p align="center"><img src="img/architecture.svg" alt="a shell, script or assistant sends commands to the winmore server, which talks to the window on the desktop; sshw carries the window home from a remote host" width="900"></p>

## What you get

<table>
<tr>
<td width="50%"><img src="img/review.png" alt="the review pane"><br>
<sub><b>Review like an editor.</b> Proposed changes sit in the untouched text, underlined in blue; the pane shows the replacement with the changed words picked out, why, and a source. <kbd>Enter</kbd> accepts, <kbd>d</kbd> drops, <kbd>Space</kbd> comments, and the program that proposed it answers in the pane.</sub></td>
<td width="50%"><img src="img/form.png" alt="a question form"><br>
<sub><b>Ask the person at the screen.</b> <code>winmore ask</code> puts a form in front of them (radio buttons, checkboxes, text, scales, a comment box on every question) and prints the answers as JSON. It is a vi-style window too: <kbd>j</kbd> <kbd>k</kbd> between questions, <kbd>Tab</kbd> into one, <kbd>Enter</kbd> to submit.</sub></td>
</tr>
</table>

<details>
<summary><b>Light theme</b> (<code>--theme light</code>): the same review, in daylight</summary>
<br>
<img src="img/review-light.png" alt="the review in the light theme">
</details>

### Features

- **Read**: the paging of more (<kbd>Space</kbd>, <kbd>b</kbd>, `/` and `?` with smart-case regular expressions, <kbd>n</kbd> and <kbd>N</kbd>, <kbd>F1</kbd> for help), a vi cursor (`h j k l w b e 0 $ gg G`, with counts), rendered markdown with `-M`, line numbers, chop or wrap, a dark and a light theme.
- **Drive it from a script**: `goto`, `search`, `mark` a range, `hl` a pattern, send `key` presses, read `status` back, `wait` until the reader quits. Anything that can run a command can use it.
- **Edit**: `v` `V` or the mouse to select; `y d c p x`, `i a o`, `:s///`, `:%!filter`. Every edit is one undo step. `:w` writes atomically, refuses if the file changed on disk, and **keeps the file it replaces**: `winmore history` and `winmore revert` put any earlier version back.
- **Mark up**: in visual mode <kbd>a</kbd> adds a note in your own words and <kbd>s</kbd> marks slop; a note that says just `keep` means *leave this alone*. Notes live in a database beside the file, each with the text it was written against.
- **Revise**: <kbd>gr</kbd> asks a model to address your notes, or `winmore propose edits.json` hands the window **your own list of changes**, each with a category, a reason and a source.
- **A journal of every change** to the notes, written by the database itself and impossible for the program to edit; `winmore journal --verify` replays it and compares.
- **Lists and logs**: `--outline` and `--stream` show a list of threads or a log, narrowed and sorted like mutt, filled by a hook or a loadable *source*.
- **Lean**: one C program that needs only libc and SQLite, and a page of plain JavaScript.

### Six modes, one keyboard

The bar always names the mode and ends with `F1 help`; [MODES.md](https://github.com/moebiusV/winmore/blob/main/MODES.md) has the rules for each.

| mode | what you are doing | how you get in |
|---|---|---|
| **NORMAL** | reading, moving, searching | the default |
| **INSERT** | typing text into the file | `i` `a` `o`, or `c` after an operator; <kbd>Ctrl</kbd>+<kbd>Enter</kbd> applies, <kbd>Esc</kbd> cancels |
| **VISUAL** | selecting | `v` `V` or the mouse |
| **ANNOTATE** | typing a note or a comment | `a` or `s` in visual mode, <kbd>Space</kbd> in a review; <kbd>Enter</kbd> saves, <kbd>Shift</kbd>+<kbd>Enter</kbd> is a new line |
| **REVIEW** | deciding on proposed changes | `gr`, or `winmore propose` |
| **FORM** | answering a form | `winmore ask` |

## Install

```sh
./configure && make && make check && make install      # honours DESTDIR and --prefix
```

That installs `winmore`, `sshw`, the page `viewer.html` and the man pages. To try it first: `./winmore open FILE`. Under WSL the window opens on the Windows desktop in Edge or another Chromium browser; with none, open the address winmore prints in any browser. See [INSTALL](https://github.com/moebiusV/winmore/blob/main/INSTALL).

## Using winmore

```sh
winmore open notes.txt            # a window; q quits, F1 shows the keys
winmore goto 120                  # drive it from the shell, or from another program
winmore search 'error|warn'       # smart-case regex; n and N step through the matches
winmore mark 10-20 yellow         # shade lines
winmore status --text             # what the window shows right now
winmore wait                      # block until the reader quits
```

Each `winmore open` starts a server of its own on a free port and opens its own window; `winmore windows` lists them and `winmore stop` ends them.

### Keys in a review

| key | does |
|---|---|
| <kbd>n</kbd> <kbd>N</kbd> | the next and previous undecided change (`]c` `[c` step through all of them) |
| <kbd>Enter</kbd> or <kbd>y</kbd> | accept the change |
| <kbd>d</kbd> | drop it: keep the original |
| <kbd>Space</kbd> | comment on it; it turns amber until the proposer replies |
| <kbd>c</kbd> | accept with your own wording |
| <kbd>u</kbd> | undecide |
| <kbd>t</kbd> | filter by category (`fact`, `tone`, `cut`, …) |
| <kbd>o</kbd> or <kbd>Tab</kbd> | into the pane to scroll it; <kbd>Esc</kbd> comes back |
| `:w` | finish: the accepted changes go in as one undo step |
| `:review cancel` · `:review off` | give the review up · edit freely meanwhile (`:review on` returns) |

<kbd>Esc</kbd> never cancels a review. Decisions and the whole discussion are saved beside the proposals as they are made, so a review can be closed and picked up again.

### Proposing changes

A program, or an assistant, writes its changes as JSON: where to find the text, what to put there, why, and optionally a category and a source.

```json
{"edits": [
  {"id": "t1", "category": "tone", "find": "very good", "replace": "good", "why": "filler"},
  {"id": "t2", "category": "fact", "find": "in 1949", "replace": "in 1948", "why": "the dates differ", "source": "[3]"}
]}
```

```sh
winmore propose edits.json            # opens the review; the text itself is left as it is
winmore review wait                   # blocks until the reader comments on a change, and prints it
winmore review reply 2 --say "fair: here is the source" --replace "in 1948 (see [3])"
```

A change whose text is not found exactly once, or that touches text marked *keep*, is listed apart and **never guessed at**.

### Questions

```sh
winmore ask questionnaire.json --wait     # prints the answers as JSON when the form is submitted
```

Exit status 0 is submitted, 3 cancelled. [`examples/questionnaire.json`](https://github.com/moebiusV/winmore/blob/main/examples/questionnaire.json) shows every kind of question; the format is in winmore(1).

### Notes and the journal

Notes are kept in a SQLite database (`$XDG_DATA_HOME/winmore`), one row each: the file, the place, the words selected, the note, and **the text it was made against**. Every change to them is appended to a journal by triggers inside the database: when, who, which row, before and after. Nothing can edit or delete an entry, and the notes as they were after any entry can be rebuilt.

```sh
winmore journal --limit 20        # the last changes, and who made them
winmore journal --verify          # replay the whole journal and compare it with the notes as they are
```

## Over ssh

```sh
sshw myserver                     # a shell on myserver, as ssh gives it: your keys, your config
myserver$ winmore open notes.txt  # the window appears on your desktop; file, git, filters and model stay there
```

If the host has no winmore, sshw uploads one; nothing is installed system-wide. Every server holds a random secret and refuses requests without it. See [docs/ssh.md](ssh.html) and sshw(1).

## Configuration

Environment variables: `WINMORE_PORT`, `WINMORE_BROWSER` (path to a browser), `WINMORE_HTML` (another viewer page), `WINMORE_PROFILE` (the window's browser profile on Windows), `WINMORE_LLM` and `WINMORE_BACKEND` (which model `gr` asks). Data goes in `$XDG_DATA_HOME/winmore` (history, notes), per-window state in `$XDG_CACHE_HOME/winmore`. See [winmore(1)](https://github.com/moebiusV/winmore/blob/main/winmore.1).

## Status

Built and tested on Linux (glibc), including under AddressSanitizer and UBSan (`make check-asan`; one source-loading test fails under the sanitizers, and did before the rename). The server is one C program and a page of JavaScript, so other Unixes should build it; reports are welcome.

## Credits and licence

By David Walther. Licensed under the [GNU GPL, version 3 or later](https://github.com/moebiusV/winmore/blob/main/COPYING). Bugs and ideas: [issues](https://github.com/moebiusV/winmore/issues).

Parent: [All Projects](https://moebiusv.github.io/) · Source: [github.com/moebiusV/winmore](https://github.com/moebiusV/winmore) · This page: [moebiusv.github.io/winmore](https://moebiusv.github.io/winmore/)
