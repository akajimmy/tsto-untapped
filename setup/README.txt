THE SIMPSONS: TAPPED OUT: UNTAPPED
====================================

Tapped Out, running natively on Windows. The setup built this copy on your PC
from your own APK, in the version you picked: online, on the Project Springfield
community server, or offline, on this PC. It is a fan project, not made or
endorsed by Electronic Arts or Project Springfield.


PLAYING ONLINE, ON PROJECT SPRINGFIELD
--------------------------------------
Double-click "Tapped Out.exe". The first start downloads the game's content
(about 4 GB) and takes much longer than later ones.

You need a Project Springfield account: https://teamtsto.org/
Sign in with the game's own login; the server emails you a code, which you type
in. Click a text box to type into it; Ctrl+V pastes.

If the game asks which town to keep: a new copy has no town of its own, so keep
the one on the server.


PLAYING OFFLINE, ON THIS PC
---------------------------
Double-click "Tapped Out.exe". You need no account and no internet connection:
the setup already downloaded the game's content, in English. Another language's
files are downloaded the first time you choose it (about 50 MB).

Your town is on a small server on this PC that starts and stops with the game.
The first line of app\_play.log is the address of the server's dashboard. For
information about configuring the server, refer to sp00nznet's GitHub page:
https://github.com/sp00nznet/tsto-springfield


CONTROLS
--------
- Left click: tap (press buttons, collect, select).
- Right mouse button, held and dragged, or W A S D: move around town.
- Right click on a building or decoration: pick it up to move it.
- Mouse wheel: zoom in and out.
- F1: settings.
- F11: fullscreen on and off.
- Escape: the phone's Back button (closes menus; in town it asks to quit).


FOLDERS
-------
- app: the game, its settings and its logs. Leave everything where it is.
- build: what the setup used to build the game. You can delete it to save about
  1.5 GB; an update then takes longer.


IF SOMETHING GOES WRONG
-----------------------
"Show log" in "Tapped Out Settings.exe" opens the folder with the game's last log:
app\_springfield.log (online) or app\_play.log (offline).
If the setup itself stopped, its log is build\setup.log.

Before you share a game log: it can hold your account id and a temporary sign-in
token. It does not hold your email address or the login code.
