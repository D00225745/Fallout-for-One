# Sophie's Diner

**[Download the game for Windows (64-bit, 2.12 GB)](https://github.com/D00225745/Sophies-Diner/releases/latest/download/SophiesDiner-Windows.zip)**

Right-click the ZIP, choose **Extract All**, then open the `SophiesDiner` folder and run **`Fallout_for_One.exe`**. That's the original project name. You can play without installing Unreal Engine.

It's Sophie's birthday. James is trying to get dinner on the table and you've got a choice between a banana peel and a bear trap. You can also let the poor man get on with his job.

![James serving dinner while Sophie chooses between two traps](docs/gameplay.jpg)

Click **Skip** to go straight to the menu, then **Play**. When the traps pop up, click one or press **1** for the left and **2** for the right. Let the timer run out to pass. **Hold to skip ahead** stops at the next choice. **Esc** pauses the game.

## Animation

I made this with Matthias Meyer and Aysu Ismail in Unreal Engine 5. I worked on the animations and helped with the level design.

The camera stays wide during play, so [this 20-second clip](https://raw.githubusercontent.com/D00225745/Sophies-Diner/main/docs/preview.mp4) gives you a closer look at James pouring a drink and raising his glass.

**Team** · Matthias Meyer, Aysu Ismail and Berk Tatar

## Code

The [DinerPause plugin](Plugins/DinerPause) handles the pause menu, timing between choices and some of the animation work. [DinerMotion.cpp](Plugins/DinerPause/Source/DinerPause/Private/DinerMotion.cpp) shows how the props follow James's hands. The full Unreal project and its third-party assets are outside this repo. The Windows download includes the complete game.
