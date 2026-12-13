# Security

Please report security problems privately through GitHub:
[Report a vulnerability](https://github.com/cux-rn/Opus/security/advisories/new). Do not open a
public issue for them.

Include what an attacker could do, the Opus version (*Settings → About*), and the steps to
reproduce it.

Parts of Opus that talk to the network, and where to look first:

- the web remote and OBS overlay (`qml/Opus/App/OverlayServer.cpp`; off by default),
- the plugin host (`qml/Opus/App/PluginManager.cpp`; plugins are off until you enable them),
- remote libraries, radio, podcasts and scrobbling clients (`qml/Opus/App/*Client.cpp`),
- the daily update check (`qml/Opus/App/UpdateChecker.cpp`).

Only the latest release gets security fixes.
