# Tailmon across devices

The Aimon server keeps one presence document per linked account. Both apps run the same pet core and pass its saved state between devices. The server protocol and limits are in [SERVER.md](SERVER.md). Installation and sign-in are in [ANDROID.md](ANDROID.md). Every device signs in with Google; without it the pet does not appear.

Windows claims the pet after five minutes away on the first input, on unlock, on resume and when its display comes back on, and with `wake` on any input while she is free (parked or nobody's). Android claims on enabling the overlay or unlocking the phone, and with `wake` when its screen turns on. Fast switching (2026-12-02): a holder that goes away parks her (`park`: lease given up at once): Windows on sleep, lock or display off, Android when its screen goes off. Since 2026-12-03 she stays drawn on the parked device's dark screen and carries on there when it lights again, unless another device took her meanwhile; the phone keeps its long poll for 10 minutes after the screen goes off (as long as she is parked there) to learn that. She stays drawn only while that device can learn it (2026-12-04, Kim: "strictly take only 1 aimon on one device"): a PC going to sleep hides her at once, and a parked device whose long poll has not answered for 35 s (standby, Doze, no network) hides her in the dark or at the wake (PC `parked_unheard`, phone `pollOkAt`); she comes back with the teleport when the claim's answer says nobody took her, so a laptop opened while the phone has her never shows her. A device in use shows a free Aimon at once, ahead of its claim's answer, when its long poll answered in the last 35 s. **Home-screen widget** (`HomeWidget.java`): Aimon 소환 in the launcher's widget list; her standing drawing on dark glass, 이 폰으로 소환 or 여기 있어요, a tap summons her here. A `wake` claim takes her only from nobody (no owner, a parked one or a lapsed lease), so a phone screen lighting up never takes her from a PC in use; a PC in use takes a parked or lapsed pet as soon as its long poll sees it. 소환 (tray, account window, app, notification, web page) brings her to a chosen device; an explicit send hands the pet to the last device of the other kind that held her. **소환 해제** (the bubble, PC and phone, 2026-12-08) sends her away from every screen: the server's `dismiss` leaves her nobody's with `away` set, every claim is refused until a 소환, and every device shows its summon icon (PC `tailmon_presence_dismiss`, phone `dismissHere`). The holder renews every 30 s with a 90-second lease and reports how long she was on its lit screen; the server turns every 60 s of that into 1 exp (SERVER.md, Exp).

Never on two screens (2026-11-30). Every change of owner names the device that may still show her (`from`). The new owner stays hidden until the presence says `clear`: `from` finished the departure animation and called `release`, or its lease ran out. Each device also hides by itself when no reply confirmed its lease within lease - 30 s, counted from when that request was sent, so an offline holder is gone before the server lets anyone else show her. A device that is not signed in, has no answer yet, or just started shows nothing (fail closed; until 2026-11-30 these cases showed her). The phone pauses polling and rendering when its screen is off; when it comes back after the lease ran out, she disappears at once and returns only after a reply.

A change in ownership starts a teleport at the current position on each screen: 360 ms each way, the effect layer's column of light (assets/effects/teleport, docs/ANIMATION.md 6) over her while her body fades in place at its own size. Parking hides her at once (the screen is dark or locked). If Windows reaches its local lease
deadline, Nyamo hides in place. If a reply confirms the same owner and sequence, she reappears at that position.
The Windows presence worker handles network traffic outside the keyboard hook. On Android, the foreground
service owns the overlay and the network workers post results to the main thread. Responses from a previous
pairing cannot update the current account's cached shortcuts or presence.

## The relay: switching in under a second (2026-12-03)

Every call to the Aimon server takes 1.2-1.7 s from Korea (half of it the redirect), and a summon chains about three of
them: the target's `summon`, the holder hearing it through its `wait`, its `release`, the target hearing that: 4-5 s. So
the devices of an account also tell each other what they do through the relay (`web/relay.py` on the web page's host,
docs/SERVER.md "Relay"), which answers in ~0.1 s, and act before the server's answers arrive. The server stays the
authority; the relay only moves the moment a device acts.

- `summon {to}`: the target (tray 이 PC로 소환, the orb, the app, the phone's widget) sends it and the server's `summon` in
  parallel; the web page sends it after the server said yes. The device showing her, hearing a `summon` for another device,
  teleports her out at once and says `gone {to}`. It stays hidden for 15 s while the server moves her (its `wait` brings
  the new presence and it `release`s as before); if the server never moves her, or a `cancel` comes, it shows her again
  only through its own renew, which confirms its seq.
- `gone {to}`: the target, hearing it from the device it last knew as her holder (or from any device when its last presence
  said nobody has her), shows her at once, continuing from the last known state. The server's presence makes it normal; a
  presence that names another owner, a missing confirmation within 10 s, or a failed summon hides her again. Until then a
  long-poll answer that is not newer than the presence she was shown on is ignored.
- `cancel {to}`: the server refused the summon: the target takes back what it showed and the holder's hold ends. A `gone`
  that answers a failed summon (`re` = the summon's nonce) and arrives late is ignored.
- Parking (sleep, lock, display off, screen off): `gone {parked}` after the park, so a device in use takes her without
  waiting for its long poll.
- Each message carries its sender, a nonce, and the presence seq the sender knew: accepted once, never older than 30 s,
  never about an older presence than the one the device applied. Nothing about it changes without the relay: no secret yet,
  relay down, an older build on the other side: everything goes through the server as before.
- `tools/relay_rules_test.mjs` runs these rules of two devices and a web page against the real server code with random
  latencies, lost and late messages and failed calls, and checks she is never on two screens.

