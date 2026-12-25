# Project Armory

An overhaul mod collection for theHunter: Call of the Wild.
This repository contains two types of mods:
1. Standard Dropzone Mods — Traditional game file modifications loaded via the dropzone folder.
2. ReShade Add-ons — Custom ReShade add-on modules (including Guided Hunt).

⚠️ Important Compatibility Notice

• Keep your game updated: Make sure your copy of theHunter: Call of the Wild is updated to the latest version before installing these mods.
• Post-patch delays: Whenever the game receives a new official update, please be patient—updating these mods to support the new patch will take some time.

📥 Downloads

You can find the packaged Main and Optional mod archives on the Releases page.

🛠️ Installation Instructions


1. Dropzone Files

1. Download the dropzone mod archive(s) from the Releases page.
2. Extract the dropzone folder directly into your game's main installation directory, right next to theHunterCotW_F.exe.
3. Add the following launch option to your game launcher (Steam / Epic Games):
text
--vfs-fs dropzone --vfs-archive archives_win64 --vfs-archive patch_win64 --vfs-archive dlc_win64 --vfs-fs .
Use code with caution.
Troubleshooting: If the launch option above fails to load the mods or causes the game to crash, use this fallback launch option instead:
text
--vfs-fs dropzone --vfs-archive archives_win64 --vfs-fs .
Use code with caution.

2. ReShade / Add-on Files

1. Make sure you have ReShade with Full Add-on Support installed on your PC for theHunter: Call of the Wild.
2. Download the add-on archive from the Releases page (or explore the source code in this repository).
3. Follow the specific README file included inside each add-on archive for detailed setup and usage instructions.

📜 License

This project is licensed under the Project Armory Community License (v1.0) — see the LICENSE file for full details.