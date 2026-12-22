# Security

[Português](SECURITY.pt-BR.md)

Othervisor is meant for **your own home network**.

- The web page of the console (port 9780) has **no password**. Anyone on the same network can change settings,
  allow a headset and read the logs. It refuses requests addressed by a name other than an IP address or
  `localhost`, and changes must carry its own header, so that a web page on the internet cannot use it through
  your browser.
- The stream between console and headset is **not encrypted**. Someone on the network can watch it, and can try
  to send inputs.
- **Updates** come from GitHub over HTTPS with the certificate checked. The list of a version is signed with a
  key of the project (ECDSA P-256), and each file must match the SHA-256 in it: someone who can change what
  GitHub serves cannot make the PS5 install their build. **This protects only updates made from 0.2.2 on**:
  0.2.0 and 0.2.1 do not look at the signature, so the update that takes them to 0.2.2 trusts HTTPS alone.
  Anyone on your network can start an update, but only to an official build. The app goes from the PS5 to the
  headset without encryption; Android refuses one that is not signed with the same key.
- The list of allowed headsets prevents accidents, not an attacker on your network.
- It runs on a modified console, inside games, with the rights that implies. There is no guarantee that it will
  not crash a game or the console.

Do not expose these ports to the internet and do not use it on public or shared networks.

## Reporting a problem

Use GitHub's private vulnerability report (the **Security** tab of the repository). If that is not available,
open an issue that says only that you have a security problem to report, without the details.
