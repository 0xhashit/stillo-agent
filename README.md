<img src="docs/readme/icon.svg" width="96" height="96" alt="">

# Stillo Agent

An AI agent overlay for the Stillo desktop. A quick double tap of Shift opens it with the cursor in the message box. It works with Claude (including your own Claude Code sign-in), ChatGPT and other models, runs local commands only after you approve them, can control apps on your desktop with your permission, and has sub-agents, projects and voice input.

![Approving desktop control](docs/readme/agent-approval.webp)

![Helpers and sub-agents](docs/readme/agent-helpers.webp)

## Build and install

    meson setup build && meson compile -C build
    makepkg -fi        # Arch and Manjaro: the stillo-agent package

Needs GTK 3, gtk-layer-shell, WebKitGTK 4.1, libsoup 3, json-glib and libsecret. Set it up in Stillo's Settings > Agent. Desktop control on Wayland uses the compositor's private protocol in `src/wayland/stillo-agent-input-v1.xml` (keep it in step with the desktop's copy).

Part of [Stillo](https://github.com/0xhashit/stillo-desktop). The sources sit at `src/agent`, the same path as in the desktop tree.
