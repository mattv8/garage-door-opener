#ifndef FIRMWARE_TARGET_H
#define FIRMWARE_TARGET_H

// The update identity: the PlatformIO environment's name, passed as -DFIRMWARE_TARGET
// in platformio.ini. There is deliberately no default; a build must name its target.
#ifndef FIRMWARE_TARGET
#error "FIRMWARE_TARGET is not defined: build a PlatformIO environment that sets it in platformio.ini"
#endif

#endif  // FIRMWARE_TARGET_H
