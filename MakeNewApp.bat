@ECHO OFF
REM This batch file generates a new Kodiak app project for Visual Studio 2022.
REM It is expected that python.exe is on your path and is version 3.0 or above.
REM Usage: MakeNewApp.bat <AppName> [SolutionFolder]
REM   SolutionFolder defaults to /Apps/.  A relative folder such as SaschaWillems goes under /Apps/.
python.exe Programs\AppGen\MakeNewApp.py %*