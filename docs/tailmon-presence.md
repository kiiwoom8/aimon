# Tailmon across devices

The Aimon server keeps one presence document per linked account. Both apps run the same pet core and pass its saved state between devices. The server protocol and limits are in [SERVER.md](SERVER.md). Installation and pairing are in [ANDROID.md](ANDROID.md).

Windows claims the pet after five minutes away on the first input, on unlock and on resume. Android claims on enabling the overlay or unlocking the phone. An explicit send hands the pet to the last device of the other kind that held her. The holder renews every minute with a three-minute lease and reports how long she was on its lit screen; the server turns every 60 s of that into 1 exp (SERVER.md, Exp). The phone pauses polling and rendering when its screen is off and caches the last known holder for offline use.

A change in ownership starts the walk off one screen and onto the other. The Windows presence worker handles network traffic outside the keyboard hook. On Android, the foreground service owns the overlay and the network workers post results to the main thread. Responses from a previous pairing cannot update the current account's cached shortcuts or presence.
