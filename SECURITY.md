# Security

OpenEmery loads files made by other people (maps, mods, scripts) and offers LAN and internet
play, so memory errors in a parser or in network code matter.

Report a vulnerability privately through **Security → Report a vulnerability** on the GitHub
repository, not in a public issue. Include the version or commit, the system, and what is needed
to reproduce it. Do not attach original game files.

Mod `.script` files are C++ run by an interpreter inside the game and are not sandboxed: only
install mods you trust.
