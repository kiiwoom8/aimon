# Tailmon across devices

The Aimon server keeps one presence document per linked account. Both apps run the same pet core and pass its saved state between devices. The server protocol and limits are in [SERVER.md](SERVER.md). Installation and sign-in are in [ANDROID.md](ANDROID.md). Every device signs in with Google; without it the pet does not appear.

Windows claims the pet after five minutes away on the first input, on unlock and on resume. Android claims on enabling the overlay or unlocking the phone. 소환 (tray, account window, app, notification, web page) brings her to a chosen device; an explicit send hands the pet to the last device of the other kind that held her. The holder renews every 30 s with a 90-second lease and reports how long she was on its lit screen; the server turns every 60 s of that into 1 exp (SERVER.md, Exp).

Never on two screens (2026-11-30). Every change of owner names the device that may still show her (`from`). The new owner stays hidden until the presence says `clear`: `from` walked her off its screen and called `release`, or its lease ran out. Each device also hides by itself when no reply confirmed its lease within lease - 30 s, counted from when that request was sent, so an offline holder is gone before the server lets anyone else show her. A device that is not signed in, has no answer yet, or just started shows nothing (fail closed; until 2026-11-30 these cases showed her). The phone pauses polling and rendering when its screen is off; when it comes back after the lease ran out, she disappears at once and returns only after a reply.

A change in ownership starts the walk off one screen and onto the other. If Windows reaches its local lease
deadline, Nyamo hides in place. If a reply confirms the same owner and sequence, she reappears at that position.
The Windows presence worker handles network traffic outside the keyboard hook. On Android, the foreground
service owns the overlay and the network workers post results to the main thread. Responses from a previous
pairing cannot update the current account's cached shortcuts or presence.
