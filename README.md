# Faster Days native — 0.1.2 source candidate

Primary target: Windows x64 Minecraft 1.26.60.5, LeviLamina 26.60.14 client (exact executable/loader guard). No binary included in the source. 26.70 is not yet supported: port against its actual client SDK before changing the guard.

## Build
GitHub Actions runs portable timing tests, then attempts a native Windows build and publishes a candidate artifact only on success. Alternatively on Windows with xmake and LLVM 22:

```
xmake f -a x64 -m release -p windows --native=y -y
xmake build -v -y FasterDays
```

Install only after successful build. Disable/remove the original Faster Days MCADDON before use. Never run both clock writers together. Back up your test world.

## Usage (intended behavior; native runtime not verified)
ModMenuBE settings: enabled, six normal presets, custom daylight/night/sunset/sunrise durations, timelapse toggle and six timelapse presets. Default normal cycle 10 min. Settings local to hosting instance. Timelapse transient: switch OFF then ON in a hosted world; does not auto-resume in another world. Turning OFF retains actual days. B-roll only; third-party time-triggered scripts may react. Local diagnostic command /fasterdays status. No automated HUD/chat/actionbar/audio/notifications.

Clock writes only on ServerLevelTickEvent; guests do not independently control host time. Normal gameplay tick rate unchanged. Honors disabled daylight cycle, sleeping players and external clock changes. Tick-based timing, longer under lag. Settings file stat and speed sampling once per second. Temporary exceptions release clock writes for two seconds before retrying; invalid settings and out-of-range world time fail closed. Native setTime packet propagation and actual engine overhead require runtime verification.

Day Counter reads Level::getTime()/24000; should follow synchronized server time. Phase boundary landing reduces but does not eliminate missed exact time triggers.

## Cinematic Sleep
Existing csCinematicPresentationFrame queries client objects, so it is deliberately not called on the server thread. A dedicated thread-safe lease candidate is available on CinematicSleep branch compat/fasterdays-sleep-lease. Until a compatible companion is installed, conservative 60-second wake fallback is used when Cinematic Sleep is loaded; without it, the short normal wake handoff is used. Existing companion main/dev branches are untouched.

## Live acceptance (pending)
- Compile/link exact SDK; test in copied world and multiplayer with Day Counter, all presets, external time changes, pause, exit/rejoin, daylight rule.
- Verify sleep and extended sunrise, native packet propagation, horde triggers separately, shader FPS and network overhead.

Vanilla presets bypass player scans, gamerule reads and sleep bridge polling. Identical settings rewrites no longer reset an active timelapse. The server tick listener remains registered for live configuration changes.
