#pragma once
#include <QString>

// Decrypts an asbru hex-encoded password (Blowfish-CBC, EVP_BytesToKey/MD5).
// Returns empty string on failure (bad input, wrong padding, etc.).
QString decryptAsbru(const QString &hexCiphertext);
