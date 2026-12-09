# Notes toward a live online service

Written 2026-12-09, after the card editor got its Move and Rank rows
(design.md section 139, issue 8). Nothing here is built. It collects what
is known about the game's network side, so the work can start from facts.

Each point says how it is known: **measured** (seen in a run), **code**
(read in the game's code, not run), or **guess**.

## Why a service is needed

The game was made for cabinets that were online. Some of what a card can
do only happens when the game talks to its operator's server:

- **Titles above 10th dan.** Promotion into the titles needs the cabinet
  on its network and the card marked as a member (`user_class` = 2, body
  byte 72, bits 5 to 7). (code)
- **The member mark itself.** Only a server reply sets it: the reply to
  the game's `start` request carries `user_1p` / `user_2p`, and 1 or 2
  there becomes the card's `user_class`. (code)
- **A card's id.** A card gets its id (record bytes 19 to 21) from the
  server at its first online game. Without an id a card is "unregistered".
  (measured, on one traced online game in an emulator)
- **Moves A and B, colors, items, ring name, clan name, emblems.** On a
  cabinet these came from server replies. The editor now sets most of
  them on the card directly. (measured)
- **Rankings.** The game reports each game's result to the server
  (`end`: experience, level, wins, items, colors) and reads ranking and
  shop points back. (code, and the `end` request measured)

Without a service, the editor can put a title on a card, but the game
never moves it. (measured, below)

## Measured on 2026-12-09

Scripted versus matches in the headless game (`vf4ft_headless`, the
card units on, two cards of the same character made for the test):
player 1 wins every match. `work/sync-kit/vs_all.sh` runs them and
`vs_read.py` reads both cards' rank, win run, loss run and points from
the game's memory after each match. The network, where on, is the
stand-in server inside the process; the member mark is its `start`
reply with `user_1p=2&user_2p=2`.

| Cards | Network | Member mark | The winner | The loser (same card kept) |
| --- | --- | --- | --- | --- |
| 8th dan both | off | none | 9th dan after 5 wins | stays (a fresh card each match) |
| 9th dan both | off | none | 10th dan after 5 wins | 8th dan after 4 losses |
| 10th dan both | off | none | nothing counts | nothing counts |
| Ouja both | off | none | nothing counts | nothing counts |
| 10th dan both | on | none | counts 4 wins, then stops: stays | 9th dan after 4 losses |
| 10th dan both | on | 1 | counts 4 wins, then stops: stays | 9th dan after 4 losses |
| 10th dan both | on | 2 | **Tsuwamono at the 5th win** | 9th dan after 4 losses |
| Ouja both | on | none | counts wins | Mosa after 3 losses |
| Ouja both | on | 2 | counts wins | Mosa after 3 losses |
| Haoh both | on | 2 | nothing counts | nothing counts |
| Ouja against 10th dan | on | 2 | nothing counts | nothing counts |

What that settles:

- **Without the network a card reaches 10th dan by playing and stops
  there.** At 10th dan and in the titles, no win and no loss counts.
- **With the network on, promotion from 10th dan up needs the member
  mark 2.** Mark 1 is not enough. Demotion needs only the network.
- **So the smallest step works.** The stand-in server already in the
  project, answering as a member, lets the game promote into the titles.
  No change to the game's code was needed for this run.
- **Rank moves only between two cards of the same rank**, in a versus
  match. (From 1st dan up, by the code; a card against the computer, or
  against a card of another rank, was seen not to count in the titles.)
- **The game refuses matches that look arranged.** When a player leaves
  the lever, the guard or the buttons alone for two matches running, the
  game marks the match (`ng_play` in its `end` report) and counts no win
  at 10th dan or above. The first runs here failed for that reason, with
  player 2 standing still.
- **A promotion also changes the costume's colors** to the new rank's,
  unless the card's colors were set by the server. (seen in the card's
  bytes; by the code this is `card_image_level_colors_apply`)

The numbers of wins and losses come from the game's own table, read
from its memory in these runs: up at 5 wins running or 5 points through
Ouja, at 7 for the next three titles, at 10 for the two after; down at
4 losses running or minus 3 points. The last steps (Teisei, Shohaoh,
Haoh) have rules of their own and need both players to be members.

Not measured: a member promoted from one title to the next (the loser
dropped a rank first, and the two were no longer equals); the steps
from Teisei up; the two-PC mode with cards and the network model on
together; any of it in the windowed game.

## What the game sends

Three kinds of HTTP exchange (as the stand-in server's own header in
`runtime/machine/net_server.c` lists them):

1. **PowerOn**: the cabinet's authentication at start.
2. **Play reports** (`/game.php`): a player starts, continues, ends.
3. **The game's own requests**, a packed form text beginning `cmd=NAME`:
   `power_on`, `message`, `select` (a card goes in: card id and access
   code; the reply has moves, emblems, items, colors), `start` (each game
   or continue; the reply adds ring name, clan name, text, and the member
   mark), `end` (game over; the game reports its results).

Two things the game decides by its own clock (code, and seen in an
emulator): the network service is closed from 01:45 to 07:00, and card
reception closes 15 minutes before the cabinet's closing time set in the
test menu. A service has to live with that or the clock has to be handled.

## What this project already has

- **A model of the network board and a stand-in server**
  (`runtime/machine/hw_dimm_net.c`, `net_server.c`), off by default. It
  runs inside the game's own process, answers every exchange above with
  replies written for testing, and connects to nothing.
- **Two-PC play** (join code, rollback). This is the project's own and
  has nothing to do with the cabinet's network. A service does not
  replace it.

So the game's side of the conversation already works here. What is
missing is a real server at the other end, and a way for the game to
reach it.

## Ways to build it

1. **Local only.** Turn the stand-in server on and have it answer as a
   member (`user_1p=2`). Titles could then be earned by playing, with no
   service at all. No rankings, nothing shared between players. Smallest
   step, and a good first test of whether promotion really starts.
2. **An own live server.** The stand-in's replies come from a real server
   over the internet: card ids, member marks, rankings, perhaps the
   dressing room on a web page. Needs hosting, accounts, and rules for
   players' data.
3. **An existing server.** The Flycast VF.NET project runs one for
   emulator players (AGPL source). It does not send the member mark or
   ranks today. Using it would need its author's agreement, and its code
   must not be copied into this repository.

## Open questions before any work

- Can the two-PC mode run with both players' cards and the network model
  on? Rank moves only in versus matches between equal cards, so titles
  earned by playing need two players. (the next test)
- A local stand-in that calls everyone a member makes titles free to
  farm between two cards of one's own. Is that acceptable for a local
  mode, with the real ladder left to a live server?
- What do the titles above level 31 need (they are stored in pairs, and
  an odd one is reset after a versus match, by the code)?
- Who may register, and what is kept about a player? A player page that
  opens by a number alone, as the existing site has, is not acceptable.
- How are cards kept honest, when the editor can set any rank?
- Should the service hours and the closing time apply?
