<img src="docs/readme/icon.svg" width="96" height="96" alt="">

# Stillo Agent

An AI agent for the Stillo desktop. A quick double tap of Shift opens it; a compact bar asks a quick question, and the full window keeps chats, projects and sub-agents. It can act on selected text (explain, rewrite, translate with Super+Shift+T), read images and screenshots, and works with Claude (including your own Claude Code sign-in), ChatGPT and other models. Local commands and desktop control run only after you approve them.

![Approving desktop control](docs/readme/agent-approval.webp)

![Helpers and sub-agents](docs/readme/agent-helpers.webp)

## Install

On Arch Linux or Manjaro, add Stillo's signed pacman repository once ([four steps on stillo.org](https://stillo.org/packages.html)), then:

    sudo pacman -S stillo-agent

[Stillo Linux](https://github.com/0xhashit/stillo-linux) comes with it. Set it up in Settings > Agent.

## Build from source

    meson setup build && meson compile -C build
    makepkg -fi

Needs GTK 3, gtk-layer-shell, WebKitGTK 4.1, libsoup 3, json-glib and libsecret. Desktop control on Wayland uses the compositor's private protocol in `src/wayland/stillo-agent-input-v1.xml`; keep it in step with the desktop's copy.

## License

Apache-2.0, see [LICENSE](LICENSE) and [NOTICE](NOTICE).

Part of [Stillo](https://github.com/0xhashit/stillo-desktop). The sources sit at `src/agent`, the same path as in the full Stillo tree, so `stillo-linux/tools/assemble-tree` can lay every repository back into one tree.
