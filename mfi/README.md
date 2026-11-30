# MFi accessory identity

`identity.pk8` (raw P-256 private key) + `certificate.p7b` (Apple MFi accessory
certificate) let the iPhone accept CarPlay at `/auth-setup`. Use with `-m local:mfi`.

Extracted from the public DiPlay 0.2.22 APK, where it is bundled and documented as
extractable (recovered from public Carlinkit firmware; not issued for this project).
It is the same identity on every device, so if Apple ever revokes it, CarPlay stops
everywhere at once.
