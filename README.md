<div align="center">

# winmore

*a "more" in a window of its own, for reading, marking up, and arguing about text, with the modes of vi*

**A small window that shows a text file, and a command line that drives it.**<br>
The window is chromeless and **keyboard driven**: the cursor and the modes of **vi** on top of the paging of **more**. A script, a shell or an AI assistant can drive it, mark it, ask the person reading questions, and put changes in front of them one at a time to accept, drop or argue with. It works the same across **ssh**, with the file and the model on the server and the window on your desktop.

[![License: GPL v3](https://img.shields.io/badge/license-GPLv3%2B-blue.svg)](COPYING)
![Window](https://img.shields.io/badge/window-Chrome%20%7C%20Edge%20%7C%20any%20Chromium-0078d4)
![Host](https://img.shields.io/badge/host-Linux%20%7C%20WSL2-orange)

</div>

winmore was called winless until December 2026. It is **one small C program** (a C compiler, `make`, and `libsqlite3` are all it needs) and one page of plain HTML and JavaScript.

| | what it is | where it runs |
|---|---|---|
| **`winmore`** | the server and the command line: holds the text, the undo, the notes; one server per window | wherever the file is: your machine, or a host over ssh |
| **`viewer.html`** | the page: draws the text, takes the keys | a chromeless browser window on your desktop (under WSL, on the Windows desktop) |
| **`sshw`** | `ssh` that carries the window home: a shell on a host whose `winmore open` shows its window on your desktop | your desktop |

<p align="center"><img src="docs/img/architecture.svg" alt="a shell, script or assistant sends commands to the winmore server, which talks to the window on the desktop; sshw carries the window home from a remote host" width="900"></p>

## What you get

- **Read**: the keys of more (Space, `b`, `/` and `?` with smart-case regex, `n` and `N`, `F1` for help) and a vi cursor (`h j k l w b e 0 $ gg G`, counts) that is always drawn as a block. Rendered markdown with `-M`, line numbers, chop or wrap, a dark and a light theme.
- **Drive it from the shell**: `goto`, `search`, `mark` a range, `hl` a pattern, send `key` presses, read back `status` of where the person is reading, `wait` until they quit. Anything that can run a command can use it.
- **Edit**: select with `v`, `V` or the mouse; `y d c p x`, `i a o`, `:s///`, `:%!filter`. Every edit is one undo step. `:w` writes atomically and refuses if the file changed on disk meanwhile, and **every write keeps the file it replaces**, so `winmore history` and `winmore revert` can put any earlier version back.
- **Mark up**: in visual mode `a` adds a note in your own words and `s` marks slop; a note whose text is just `keep` says *leave this alone*. Notes live in a database beside the file, not in it.
- **Revise**: `gr` asks a model to address your open notes; its proposals come back as changes you review. Or **hand it your own list**: `winmore propose edits.json` puts any program's proposed edits in front of the reader, each with a category, a reason and a source.
- **Review like an editor**: the changes are underlined in blue in the untouched text, and a pane at the bottom shows the replacement and why. `Enter` accepts, `d` drops, `Space` comments, and the program that proposed it answers in the pane; accepted changes go in as one undo step, and are committed if the file was clean.
- **Ask**: `winmore ask form.json --wait` puts a form (radio buttons, checkboxes, text, scales, notes, required questions, comment boxes) in front of the person and returns their answers as JSON.
- **Lists and logs**: `--outline` and `--stream` show a list of threads or a log, narrowed and sorted like mutt, filled by a hook or by a loadable *source* (the chronicle archive is one).
- **Over ssh**: `sshw HOST`, and then `winmore open notes.txt` on the host opens its window on *your* desktop. See [docs/ssh.md](docs/ssh.md).

### Six modes, one keyboard

The bar always names the mode and ends with `F1 help`. `Esc` goes back to the mode the window is in; the rules for each are in [MODES.md](MODES.md).

| mode | what you are doing | how you get in |
|---|---|---|
| **NORMAL** | reading, moving, searching | the default |
| **INSERT** | typing new text | `i a o`, or `c` after an operator; `Ctrl-Enter` applies, `Esc` cancels |
| **VISUAL** | selecting text | `v` `V` or the mouse |
| **ANNOTATE** | typing a note or a comment into the pane | `a` or `s` in visual mode; `Space` in a review. `Enter` saves, `Shift-Enter` is a new line, `Esc` discards |
| **REVIEW** | accepting, dropping or discussing proposed changes | a review opens (`gr`, or `winmore propose`) |
| **FORM** | answering a form | `winmore ask` |

In a **review**: `n` `N` the next and previous undecided change, `]c` `[c` any change, `Enter` or `y` accept, `d` drop, `Space` comment, `c` your own wording, `u` undecide, `t` filter by category, `o` or `Tab` to the pane (`j k` scroll it), `:w` finish, `:review cancel`, `:review off` to edit the text meanwhile, `:accept all [category]`. `Esc` never cancels a review.

In a **form**: `j k` `n` `N` between questions, `Tab` or `i` into one (`Tab` and `j k` walk its options), `Enter` or `Esc` out of it, `1`-`9` choose, `a` its comment box, `Enter` or `s` submit, `q q` cancel.

## Install

```sh
./configure && make && make check && make install        # honours DESTDIR and --prefix
```

`make install` also installs `sshw`, the man pages, and the page `viewer.html`. To try it without installing: `./winmore open FILE`.
Under WSL the window opens on the Windows desktop in Edge or any Chromium browser; with none, open the address winmore prints in any browser.
See [INSTALL](INSTALL).

## Using it

```sh
winmore open notes.txt            # a window; q quits, F1 shows the keys
winmore goto 120                  # drive it from the shell (or from another program)
winmore search 'error|warn'       # smart-case regex; n / N step through matches
winmore mark 10-20 yellow         # shade lines
winmore hl 'TODO' blue            # highlight a regex everywhere
winmore status --text             # what the window shows right now
winmore wait                      # block until q is pressed or the window closes
```

Every `winmore open FILE` starts its own server on a free port and opens its own window, so opening never disturbs another; `winmore windows` lists them, and with several open, commands ask which (or take `--port N`). `winmore stop` ends them.

### Proposing changes, and talking about them

A program, or an assistant, writes its edits as JSON: where to find the text, what to put there, why, and optionally a category and a source.

```json
{"edits": [
  {"id": "t1", "category": "defect", "find": "very good", "replace": "good", "why": "filler"},
  {"id": "t2", "category": "fact", "find": "in 1949", "replace": "in 1948", "why": "the dates differ", "source": "[3]"}
]}
```

```sh
winmore propose edits.json        # opens the review; the text is left as it is
winmore review wait               # blocks until the reader comments on a change, and prints the comment
winmore review reply 2 --say "fair: here is the source" --replace "in 1948 (see [3])"
```

An edit whose text is not found exactly once, or that touches text the reader marked *keep*, is listed apart and **never guessed at**. Decisions and discussion are saved beside the proposals (`edits.state.json`) as they are made, so a review can be closed and picked up again, and what was decided, and said, stays as a record.

### Questions for the person at the screen

```sh
winmore ask questionnaire.json --wait     # prints the answers as JSON when the form is submitted
```

Exit 0 means submitted, 3 cancelled. The format is in winmore(1) (QUESTION FORMS); [`examples/questionnaire.json`](examples/questionnaire.json) shows every kind of question. Every form with its answers is also kept in the chronicle archive.

### Notes, and the journal behind them

Notes are kept in `~/.local/share/winmore/winmore.db` (SQLite), one row each: the file, the place, the words selected, the note, and **the text it was made against**, so a note can always be shown on its own revision. Every change to the notes (and to the reviews recorded beside them) is written to an **append-only journal by triggers inside the database**: when, who, which row, before and after. Nothing can edit or delete the journal, and the notes as they were after any entry can be rebuilt from it.

```sh
winmore journal --limit 20        # the last changes, with who made them
winmore journal --verify          # replay the whole journal and compare it with the notes as they are
```

## Over ssh

```sh
sshw myserver                     # a shell on myserver, as ssh would give you (your keys, your config)
myserver$ winmore open notes.txt  # the window appears on your desktop; the file, git, filters and the model stay on myserver
```

The first time a host has no winmore, sshw uploads one; nothing is installed system-wide. Every server holds a random secret and refuses requests without it. See [docs/ssh.md](docs/ssh.md) and sshw(1).

## Configuration

Environment variables: `WINMORE_PORT`, `WINMORE_BROWSER` (path to a browser), `WINMORE_HTML` (an alternative viewer page), `WINMORE_PROFILE` (the window's browser profile on Windows), `WINMORE_LLM` and `WINMORE_BACKEND` (which model `gr` asks). Data lives in `$XDG_DATA_HOME/winmore` (history, notes), per-window state in `$XDG_CACHE_HOME/winmore`.

## Status

Built and tested on Linux (glibc), including under AddressSanitizer and UBSan (`make check-asan`; one source-loading test fails under the sanitizers, and did before the rename). Developed under WSL2 with the window on the Windows desktop. The page for a list's source is `winmore_source.h` (ABI 1). Reports from other systems are welcome.

## Credits and licence

By David Walther. Licensed under the [GNU GPL, version 3 or later](COPYING). Bugs and ideas: [issues](https://github.com/moebiusV/winmore/issues).

Parent: [All Projects](https://moebiusv.github.io/) · Source: [github.com/moebiusV/winmore](https://github.com/moebiusV/winmore) · This page: [moebiusv.github.io/winmore](https://moebiusv.github.io/winmore/)
