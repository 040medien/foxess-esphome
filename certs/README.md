# TLS certificate

Run `./tools/generate_cert.sh` from the project root before compiling.

This generates a fresh RSA-2048 self-signed certificate with `CN=monitor`,
matching the FoxESS gateway's expected TLS 1.2 ECDHE-RSA profile. The certificate
and private key are embedded into `components/foxess_gateway/foxess_certificates.h`.
That generated header **contains a private key** and is excluded from Git.

Do not run the generator from a shared/public machine or distribute generated
firmware images unless you understand the private-key exposure implications.
The inverter's weak certificate validation is a known limitation; isolate the AP.

To intentionally rotate the certificate, delete the existing generated `.crt`,
`.key`, and `.h` files, then rerun the generator and reflash.
