macOS: moving the data directory to an external disk
====================================================

The data directory grows with the block chain. This guide moves it to another disk and starts the wallet
from there. See [build-osx.md](build-osx.md#running) for where the data directory is; by default it is
`~/Library/Application Support/Raven`.

Before you start
----------------

1. Back up the wallet: the words of the seed, and `wallet.dat`.
2. Use a disk formatted as APFS. Other formats have not been tested.
3. The disk needs room for the whole data directory and its growth; see the size with
   `du -sh ~/Library/Application\ Support/Raven`.
4. Quit the wallet and wait until it has shut down.

Copy the data directory
-----------------------

Replace `MyDisk` with the name of your disk:

```
cp -Rp ~/Library/Application\ Support/Raven /Volumes/MyDisk/Raven
```

Start the wallet with it
------------------------

```
open -a Raven-Qt --args -datadir=/Volumes/MyDisk/Raven
```

Use the name the application has in your Applications folder. To start it with a click, open Script
Editor, choose File > New, enter the following line, and save it with the file format Application:

```
do shell script "open -a Raven-Qt --args -datadir=/Volumes/MyDisk/Raven"
```

Check that the wallet shows your balance and that it continues to synchronise. The wallet does not start
without the disk; connect it first.

Free the space
--------------

Only when all of this works, and the backup is in a safe place, delete the old
`~/Library/Application Support/Raven`.
