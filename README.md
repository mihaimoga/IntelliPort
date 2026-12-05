![IntelliPort.png](IntelliPort.png)

Download:
- [IntelliPortSetup.msi](https://www.moga.doctor/freeware/IntelliPortSetup.msi)
- [IntelliPort.zip](https://www.moga.doctor/freeware/IntelliPort.zip)

## Introduction

_IntelliPort_ is a free (as in “free speech” and also as in “free beer”) serial port / socket logger. Running in the Microsoft Windows environment, its use is governed by [GNU General Public License v3.0](https://www.gnu.org/licenses/gpl-3.0.html). _IntelliPort_ is written in C++ and uses pure Win32 API and STL which ensures a higher execution speed and smaller program size. By optimizing as many routines as possible without losing user friendliness, _IntelliPort_ is trying to reduce the world carbon dioxide emissions. When using less CPU power, the PC can throttle down and reduce power consumption, resulting in a greener environment. I hope you enjoy _IntelliPort_ as much as I enjoy coding it!

_IntelliPort_ is a program that you can use to connect to other computers, using either your null modem cable or Ethernet connection. _IntelliPort_ records the messages passed to and from the computer on the other end of your connection. Therefore, it can serve as a valuable troubleshooting tool when setting up and using your modem. To make sure that your modem is connected properly or to view your modem’s settings, you can send commands through _IntelliPort_ and check the results. _IntelliPort_ has scroll functionality that allows you to look at received text that has scrolled off the screen. You can use _IntelliPort_ to transfer large files from a computer onto your portable computer using a serial port rather than going through the process of setting up your portable computer on a network. _IntelliPort_ is designed to be an easy-to-use tool and is not meant to replace other full-feature tools available on the market. You can use _IntelliPort_ to perform the specific tasks described above, but do not attempt to use _IntelliPort_ for more complex communication needs.

## Getting started

### Install IntelliPort using the installer

- Download the installer
- Run the executable binary and follow the installation flow

The installer will likely require Administrative privileges in order to install _IntelliPort_ (and later, to update _IntelliPort_ or install or update plugins, or anything else that requires writing to the installation directory). If you do not have Administrative privileges, you either need to tell the installer to use a location where you do have write permission (though that may still ask for Administrator privileges), or you may choose not use the installer and instead run a portable edition from a directory where you have write permission.

### Install IntelliPort from zip

These instructions will allow you to run a portable or mini-portable (also called “minimalist”), without requiring administrative privileges.

- Create a new folder somewhere that you have write-permission
- Unzip the content into the new folder
- Run _IntelliPort_ from the new folder

The portable zip edition of _IntelliPort_ can be removed by deleting the directory they came in. If you manually set up file associations or context-menu entries in the OS, it is your responsibility to remove them yourself.

### Windows on Arm and high-DPI displays

_IntelliPort_ can be built as a native ARM64 application, for Windows on Arm devices. The installer carries the x64 build, which Windows 11 on Arm runs through its x64 emulation. To build the native version, install the _MSVC Build Tools for ARM64/ARM64EC (Latest)_ and _C++ MFC for Latest Build Tools (ARM64/ARM64EC)_ components of Visual Studio, then build the `ARM64` platform of the solution (the `genUp4win` updater is built together with the application):

```cmd
msbuild IntelliPort.sln /p:Configuration=Release /p:Platform=ARM64
```

The executable is written to the `ARM64\Release` folder.

_IntelliPort_ is Per-Monitor V2 DPI aware, so Windows does not stretch its window to match the scale of the display, and the interface stays sharp on high-DPI and mixed-DPI setups. When you move the window to a monitor with another scale, or change the scale in the Windows settings, the ribbon, the status bar and the font of the log are resized at once, without restarting _IntelliPort_. This needs Windows 10 version 1703 or later; older versions of Windows use the scale of the primary monitor for every monitor, as before.

## Working with Files

A “file” is the basic unit of what is edited in _IntelliPort_, but that term actually covers multiple related concepts. Primarily, the “file” is the series of bytes stored on a disk or other storage medium and accessed through your computer’s filesystem; and pedantically, if the document you are editing has never been saved to the filesystem, it’s not technically a file, though common usage applies that term to unsaved documents as well. The “document” refers to the text being edited, whether it’s a new, unsaved document, or whether it’s a document that’s been previously saved as a file on the filesystem. And finally, in _IntelliPort_, each document is presented in a Tab in one of the two Views of the _IntelliPort_ user interface, which are the graphical containers which _IntelliPort_ uses to manipulate files and other documents, though many users think of the user interface element as the “file” as well.

The **main button** contains many of the normal file-operation actions found in most applications. _IntelliPort_ also includes other custom actions which are useful to understand.

- **New**: Creates a new document, and displays that empty document in a Tab in the active View.
- **Open**: Opens an existing file from the filesystem, and displays that document in a Tab in the active View.
- **Save**: Saves the current document to the filesystem using the same filename. 
 If the document does not currently have a file associated with it, this action will be grayed out and the menu entry cannot be used. Use **Save As** instead.
- **Save As**: Saves the current document to the filesystem, prompting for the new filename to use. 
 If the document had previously been saved to a file, this will create as new copy of the file, and _IntelliPort_ will continue working with the document associated with the new file, leaving the old file with the contents that were last saved.
- **Close**: Closes the active document, prompting to save if it has been modified since it was opened or created.
- The **Print** action will pull up a Windows-standard print dialog, from which you can choose your printer and send your text to the selected printer. 
 Normally, it will print the whole document, but you can use the print dialog to choose only certain pages; if you have an active selection in the editor, only the selected text will be printed.
- **Exit**: Closes the _IntelliPort_ application.

The **Clipboard** menu features typical editing commands which any Windows user should be familiar with:

- **Cut**: will remove any selected text from the document and place it on the Windows clipboard.
- **Copy**: will put a copy of any selected text on the Windows clipboard; document content is unaltered.
- **Paste**: if the Windows clipboard contains text, this will insert a copy of that text at the point of the caret; if text is selected when this command is executed, the selected text will be replaced by the text from the clipboard; if the clipboard does not contain text, nothing will happen.
- **Delete**: will remove any selected text from the document.
- **Select All**: selects all text in the document into a stream selection.

![Configure dialog](IntelliPort-Configure.png)

The **HyperTerminal** menu features the application's most important functions:

- **Configure**: allows either serial port or TCP/UDP socket configuration for _IntelliPort_.
- **Connect**: creates the remote connection using the current configuration. In TCP server mode, _IntelliPort_ waits for a client in the background, so the window stays responsive, and the _waiting for a client_ dialog has a **Cancel** button to give up waiting. Once connected, _IntelliPort_ reopens the connection by itself, once a second, whenever it is lost later, for example when a USB serial adapter is unplugged and plugged back in or when a network connection drops.
- **Disconnect**: closes the remote connection, stops the attempts to reopen a lost one and ends the wait for a TCP client.
- **Send Text**: sends text to remote connection.

The **Control Lines** panel shows the control lines of the serial port while a serial connection is up. Its check boxes are cleared and unavailable when _IntelliPort_ is not connected, while a lost connection is being restored and for TCP/UDP sockets:

- **DTR** and **RTS**: the lines that _IntelliPort_ drives. A check mark means that the line is raised. When the port is opened, the lines that the flow control does not drive are raised, whatever state an earlier session left them in; click the check box to toggle such a line. When the flow control chosen in **Configure** drives a line (**CTS/RTS** and **DSR/RTS** drive RTS, **CTS/DTR** and **DSR/DTR** drive DTR), its check box keeps showing the state of the line but cannot be clicked, because the serial driver does not allow changing it. After a lost connection has been restored, the lines that you toggled are set again.
- **CTS** and **DSR**: the lines that the remote device drives. Their check boxes only show the state of the lines (a check mark means that the line is raised) and cannot be clicked.

## Roadmap

This roadmap outlines where _IntelliPort_ is heading. It brings together planned improvements, ideas for features that are not available yet, and the maintenance work that goes into every release. Items are grouped by horizon rather than by date, and their order may change as feedback arrives or as the libraries _IntelliPort_ builds on evolve, so please treat it as a statement of intent, not a promise. For everything that has already shipped, see the [Release Notes](https://github.com/mihaimoga/IntelliPort/releases).

_Last reviewed: December 2026 (version 1.47 in development)._

### Now (in progress and ongoing)

- **Up-to-date components**: each release picks up the latest Microsoft Edge WebView2 (embedded browser) and genUp4win (automatic updates). Version 1.47, now in development, continues this work and also keeps the **Check for Updates** dialog open when no new version is found; the application exits only after it launches an installer.
- **Stability, security and performance**: bug fixes, security updates and performance tuning continue alongside new features, so that _IntelliPort_ stays fast and small.

### Next (planned, next in line)

- **Remember settings between sessions**: the serial port or TCP/UDP socket settings chosen in **Configure** are kept only while _IntelliPort_ is running, and every new start falls back to the defaults (no serial port configured, sockets set to 127.0.0.1 on port 8080). Saving them would let you reconnect in a couple of clicks.
- **Logging options**: optional timestamps for received data, and a log that is written to a file as data arrives, so that long captures do not depend on saving by hand. Today the log lives in the window and is saved manually with **Save As**.

### Later (planned, larger efforts)

- **Terminal options**: choose the font and its size for the log (it is fixed to Consolas 10 pt today), and keep the choice together with the other saved settings.
- **Richer sending**: a history of recently sent texts, a choice of line ending (none, CR, LF or CRLF) and sending the contents of a file, building on **Send Text**, which sends one text at a time today.

### Under consideration (ideas, not yet committed)

- **Hex view and binary data**: show received bytes in hexadecimal next to their text and send raw bytes. Today everything received is displayed as UTF-8 text and everything sent is UTF-8 text.
- **More interface languages**: the interface already comes in Romanian, Russian, German, English, French, Italian, Spanish and Greek. Translations into other languages, for example Turkish, Chinese or Czech (which the genUp4win updater already supports), are welcome as pull requests.
- **Automated builds**: a GitHub Actions workflow that builds the Win32, x64 and ARM64 configurations for every pull request, so that contributions get quick feedback.

### Help shape the roadmap

Want to see something sooner, or have an idea that is not listed here? [Open an issue](https://github.com/mihaimoga/IntelliPort/issues) or start a conversation in [Discussions](https://github.com/mihaimoga/IntelliPort/discussions). Contributions are welcome as well: any item above can be picked up through a pull request, as described in the next section. For enhancements, the issue must be approved by a project administrator (it will carry the `Accepted` label) before the pull request can be merged, so it is best to open the issue before you start coding.

## Create and Submit your Pull Request

As noted in the [Contributing Rules](https://github.com/mihaimoga/IntelliPort/blob/main/CONTRIBUTING.md) for _IntelliPort_, all Pull Requests need to be attached to a issue on GitHub. So the first step is to create an issue which requests that the functionality be improved (if it was already there) or added (if it was not yet there); in your issue, be sure to explain that you have the functionality definition ready, and will be submitting a Pull Request. The second step is to use the GitHub interface to create the Pull Request from your fork into the main repository. The final step is to wait for and respond to feedback from the developers as needed, until such time as your PR is accepted or rejected.

## Acknowledges

This open source project uses the following libraries:

- Stefan-Mihai MOGA's [genUp4win](https://github.com/mihaimoga/genUp4win)
- PJ Naughter's [CEnumerateSerial](https://www.naughter.com/enumser.html)
- PJ Naughter's [CHLinkCtrl](https://www.naughter.com/hlinkctrl.html)
- Larry Antram's [CRingBuffer](https://www.codeproject.com/articles/Fast-Ring-Buffer-for-Incoming-Winsock-Textual-Data)
- PJ Naughter's [CSerialPort2](https://www.naughter.com/serialport.html)
- PJ Naughter's [CVersionInfo](https://www.naughter.com/versioninfo.html)
- PJ Naughter's [CWSocket](https://www.naughter.com/w3mfc.html)
