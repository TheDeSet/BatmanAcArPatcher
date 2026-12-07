<p align="center">
  <img src="assets/BatmanAcArPatcherLogo.png" alt="Batman: Arkham City — AR Training Patcher" width="420">
</p>

# Batman: Arkham City – AR Training Patcher

A lightweight standalone Windows app that fixes the bug in **Batman: Arkham City** GOTY edition (but probably will work with standard edition as well) where AR Training missions never start.

---

## How to Use

1. **Close the game** before patching so it does not break anything.
2. Download `BatmanAcArPatcher.exe` from the **Releases** page and run it.
3. Select or drag and drop your save file (`Save0.sgd` or `Save1`–`Save3.sgd`):
   - **Steam:** `C:\Program Files (x86)\Steam\userdata\<SteamID>\200260\remote\Save0.sgd`
   - **Documents:** `Documents\WB Games\Batman Arkham City GOTY\SaveData\<ProfileID>\Save0.sgd`
4. Check the statuses shown for **Normal game** and **New game+**.
5. If either mode shows **Bugged**, click **Patch**.
6. Launch the game and play normally. As you load in, you should get a notification that AR Training is now available.

This app _should_ be foolproof, but if your save file somehow ends up corrupted, the app always makes a backup file just in case. It will be named along the lines of `Save0.sgd.bak`. Simply delete the corrupted `Save0.sgd` and rename `Save0.sgd.bak` to `Save0.sgd`.

---

## Why This Bug Happens

To my understanding, in Chapter 2, when leaving the Church, the game triggers the starting point for AR missions, which are supposed to be added to your map when you cross the bridge to the Steel Mill. However, if Victor Zsasz's phone call mission is active at that time, the game postpones the AR Training call.

Due to how the game's scripts work, the fallback check that clears the delay and starts the missions only fires in Chapter 2. And evidently does not always work correctly. If you advance into Chapter 3 or later before it triggers, the flag for starting AR missions in your save file is never set and AR Training beacons remain permanently locked. This can occur in both normal game and new game+ separately.