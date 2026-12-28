#pragma once

// The release a player sees under Setup > Firmware and in `updater status`.
// Sync compares it with the newest public release and offers the update, so keep
// releases as three numbers. Anything else (plain ASCII) is a build of your own,
// which Sync leaves alone.
// Raise it for every firmware file that leaves the bench, then `make release`.
constexpr char kFirmwareVersion[] = "1.0.11";
