---
title: Connections
description: See and control another computer over VNC or RDP.
---

## Add a computer

Press <kbd>Ctrl</kbd>+<kbd>N</kbd> and type its address:

- VNC: `192.168.1.20`, `server:1` or `vnc://server:5901`
- RDP: `office-pc`, `10.0.0.5` or `rdp://server:3389`

Fill in the user name and the domain only if the server asks for them. <kbd>Ctrl</kbd>+<kbd>O</kbd> opens a `.rdp` or `.vnc` file instead.

**Remember Password** keeps the password in the keyring.

## The first connection

Connections shows the fingerprint of the remote computer. Check that it is the same on the other side, then choose **Trust and Connect**.

> If the identity of a known computer changes, a warning appears. Continue only if you know why it changed.

## While connected

- **Match Window Size** resizes the remote desktop with the window. **Fit to Window** scales the picture.
- **View Only** lets you watch without touching anything.
- **Send Keys** sends combinations your own computer would keep for itself, such as <kbd>Ctrl</kbd>+<kbd>Alt</kbd>+<kbd>Delete</kbd>, <kbd>Super</kbd> and <kbd>Print Screen</kbd>.
- **Take a Screenshot** saves the remote screen in **Pictures > Screenshots**.
- <kbd>F11</kbd> turns full screen on and off.

Choose **Connection > Disconnect** when you are done.

## Share this computer

To be controlled instead, see [Sharing](help:dev.sinty.sharing/index).
