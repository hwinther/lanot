# prometheus_ota

For now only the last step of an update: whether to keep the new image. Fetching one comes later, see phase 5 of
[the firmware plan](../../../../docs/cpp-firmware-plan.md).

An image installed over the network runs on trial. Until it is confirmed, the bootloader goes back to the previous image
at the next reset, whatever the reason for that reset is. An image flashed over USB is not on trial.

## When a new image is confirmed

The servers have to have their ports open, and one of these has to be true:

1. **It is on the network.** The normal case, a few seconds after startup.
2. **There are no credentials, and the setup network is up.** There is nothing to connect to, and the device can be
   reached. This does not count when credentials are stored that this image cannot read: then the image is at fault.
3. **The access point seems to be off.** The image has run for 10 minutes, the setup network has worked, and every
   attempt to connect ended with "no such network". If the network answered even once, with a wrong password or without
   an address for example, this rule is out until the next restart, because the image may be the reason.

Otherwise it stays on trial for as long as it runs and keeps trying to connect. It does not restart by itself.

| Situation | What happens |
|---|---|
| The access point is off for an hour after the update | Confirmed after 10 minutes |
| The power goes within those 10 minutes | Back to the previous image; the update has to be repeated |
| The image crashes before it is confirmed | Back to the previous image |
| The image cannot get onto a network that is there | On trial until the next reset, then back |
| The image cannot read NVS, for want of free pages or because of a newer format | Back at once, without erasing NVS |
| The image cannot find any network because its radio does not receive | Confirmed by rule 3 if the setup network came up. This is the hole in the rule: from outside it looks like an access point that is off. |

The rule is in `image_check.cpp`, which has no platform dependencies and is tested in `src/firmware/test`.
`confirm_when_working()` asks it once a second.
