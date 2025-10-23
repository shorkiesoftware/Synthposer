# SynthPoser
A **SYNTH**etisized audio com**POSER** for Windows. Create custom synth instruments, compose them into a song, and export it to a WAV file. 

#
![alt text](screenshot_1.png "Opening Screen")
![alt text](screenshot_2.png "Song Composition")
![alt text](screenshot_3.png "Instrument Customization")


# Dependencies
* Microsoft Visual C++
* *user32.lib*, *dsound.lib*, *d2d1.lib*, *dwrite.lib*, and *ole32.lib*

# How to Build
Run *build.bat* to compile. You must have your environment variables set up to execute the MSVC compiler from the command line. Either run the *vcvars64.bat* script (most likely located in C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build) prior to running the *build.bat*, or run *build.bat* from the *x64 Native Tools Command Prompt for VS 2022* terminal (most likely located in C:\ProgramData\Microsoft\Windows\Start Menu\Programs\Visual Studio 2022\Visual Studio Tools\VC).
