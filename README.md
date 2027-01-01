**Built on [retrora1n](https://github.com/epf78tv/retrora1n) by epf78tv, which laid the foundation for this project.**

# retrost0rm

**iOS 6.1.4 on the iPhone 7.** This guide takes you from a stock iPhone 7 to a working iOS 6, step by step. The script downloads Apple's original firmware and Skeuse's ready-made files, puts iOS 6 together on your own Mac, installs it and starts it.

retrora1n brought [Skeuse](https://github.com/KiwiOnGit/Skeuse) from the iPhone SE to the iPhone 7. This fork of it adds:
- Skeuse's cellular support (by KiwiOnGit and erhoof), working mobile data and APN settings
- WPA2/WPA3 mixed Wi-Fi
- taps from the Taptic Engine all over the system, vibration, and a repaired Home button click
- a dark mode that keeps the look of iOS 6
- Apple's own Siri, with the certificate of your phone
- swiping back from the left edge, like on newer iPhones
- a working microphone, and a camera that stops refocusing all the time
- signing in to your Apple ID with the code from your other devices
- your iCloud Reminders, with the help of your Mac
- Safari with a current engine, by [WebKit6](https://github.com/aronsz26/WebKit6)
- better [protection](#security): a firewall, a question before a new computer may connect, SSH with a key of your own, and Bluetooth that ignores strangers
- certificates for Apple's servers that still count after January 2027
- saving the phone's activation files and its device key, tweaks for today's services, and a brightness slider in the app switcher

![Dark mode in Messages, Settings, Calendar, Notes and Reminders](docs/dark-mode.png)

> [!WARNING]
> **Work in progress.** This is a first version of the guide, and [some parts](#what-works) don't work or haven't been tested yet. All steps have run on a real iPhone 7, but only on one. The changes of the last days of December 2026 have been tested piece by piece, but **nobody has installed this exact version on a phone yet.** Installing often needs several tries. Unless you want to help with testing, wait for the first release.
>
> Installing **erases the phone**. And iOS 6 only starts with help from your Mac: after every restart you have to [boot it](#4-boot) again.

**Contents:** [What works](#what-works) · [What you need](#what-you-need) · [1. Save your activation files](#1-save-your-activation-files) · [2. Build](#2-build) · [3. Install](#3-install) · [4. Boot](#4-boot) · [5. Set up](#5-set-up) · [6. Cellular](#6-cellular-experimental) · [iCloud](#icloud) · [Everyday use](#everyday-use) · [Security](#security) · [Problems](#problems) · [Back to iOS 15](#back-to-ios-15)

## What works
Tested on an iPhone 7 A1660 (`iPhone9,1`), unless it says otherwise. ✅ works, 🧪 needs more testing, ❌ doesn't work yet.

| What | State |
|---|---|
| ✅ Wi-Fi | WPA, WPA2 and WPA2/WPA3 mixed. Networks that only allow WPA3 can't be joined. |
| ✅ Home button click | Three strengths, like on iOS 10. |
| 🧪 Haptics and vibration | Taps at the places where newer iPhones have them, for example switches, pickers, sliders, lists, menus, the keyboard, Notification Center and a wrong passcode. Apps and tweaks can ask for taps of their own, as on iOS 10 and later. This version of the taps hasn't been felt on a real phone yet. The phone vibrates again for calls and messages. |
| 🧪 Microphone | Recordings, video, Siri and calls. In calls, the other side now hears you better, without the gaps from before. |
| ✅ App Store | Works without extra tweaks. Most apps made for iOS 5 or later used to fail when they opened their database. That is fixed, tested with Core Data itself, but not with many apps yet. |
| 🧪 Signal and carrier name | Works on `iPhone9,1`, it can take a few minutes after a start. Not tested on `iPhone9,3`. |
| ✅ Mobile data | Works over LTE on `iPhone9,1`, also with your own APN. Not tested on `iPhone9,3`. |
| 🧪 SMS | The hidden messages that the phone exchanges with the carrier for voicemail go out and arrive over LTE. Writing with someone in the Messages app hasn't been tested yet. |
| ✅ Calls (VoLTE) | Work over LTE on `iPhone9,1`, on the earpiece and the loudspeaker. A call also wakes the phone from sleep, it rings within a second or two. Not tested on `iPhone9,3`. |
| 🧪 Screen off at your ear | iOS 6 never switched on the proximity sensor of the iPhone 7, so the screen stayed on during calls and a cheek could press its buttons. Now the sensor measures, but nobody has made a call with it yet. |
| 🧪 Recents, call time and data usage | Calls show up in Recents, missed calls get their badge, and Settings > General > Usage counts call time and cellular data. Recents has only been tested with simulated calls so far. |
| 🧪 Alarms | Ring on time with the screen off. The phone also wakes up by itself from deep sleep at a planned time. A real alarm after a night without the cable hasn't been tested yet. |
| 🧪 Camera | Photos have 8 megapixels (front camera: 1.2). Panoramas work, also several in a row. Videos are recorded in Full HD (front camera: 720p), and the iPhone's video chip compresses them, so a minute takes around a hundred megabytes. The light works as a flash, while filming, and in flashlight apps, also when it blinks or gets brighter step by step. Tapping for the right exposure and holding it work, too. The camera is ready in less than a second and no longer refocuses all the time. There is no HDR. Only tested with the iPhone lying in the dark so far, and panoramas not yet on the Camera app's own screen. |
| ✅ Videos | H.264 videos, the usual kind, show all their pictures in the right order. Before, many videos from the web had most pictures in the wrong order, and some apps took them for damaged. After a jump within a video, the picture could stand still for up to ten seconds, depending on the video, and while it was paused some pictures never came. That is fixed. In Full HD films with a complete picture only every ten seconds, moving the slider can still take about four seconds. Videos from old phones (H.263 and MPEG-4) play, too. Rare kinds with 10-bit color or 4:2:2 don't. |
| ✅ Dark mode | In Apple's apps, on the pages of the App Store and the iTunes Store, in Cydia, on the search page of the Home Screen, on the keyboard, and from the first moment while an app opens. Each app can keep its light look. Apps with a theme of their own stay as they are: Camera, Weather, Calculator, Compass, Voice Memos, Stocks, Passbook and Game Center. In Maps, the bars get dark, the map doesn't. Other apps may have details that are still light. |
| ✅ Swipe from the left edge to go back | Like in newer versions of iOS: the page follows your finger and glides on at its speed. |
| ✅ Modern websites in Safari | WebKit6 replaces the engine under Apple's Safari. Tested with big sites such as Wikipedia, Reddit, Amazon, YouTube and OpenStreetMap. You can leave Safari while a page is still saving something. It carries on when you come back. This build repairs two faults of WebKit6 1.1.3: a known security hole (CVE-2026-111497), and a crash on this iPhone in the login window of public Wi-Fi networks and in other apps. |
| ✅ Emoji keyboard | The bar with the categories used to be empty. Fixed, along with other pictures that stayed blank because of their width. |
| ✅ Software updates are off | iOS 6 would otherwise find iOS 15 for the iPhone 7, download it by itself on Wi-Fi and offer to install it. **Settings > General > Software Update** now says that your software is up to date. |
| ✅ Signing in to iCloud | iOS 6 now asks for the six-digit code by itself, see [Signing in with your Apple ID](#signing-in-with-your-apple-id). Tried with a real account that has two-factor authentication. |
| 🧪 Signing in to the other services | Messages, FaceTime, Game Center, the App Store and iTunes ask for the code in the same way. Nobody has signed in to them with a real account yet. |
| 🧪 iCloud | See [iCloud](#icloud). |
| 🧪 After January 2027 | Apple is replacing the certificates that older iPhones need for signing in, push notifications, iMessage and FaceTime. This version already has the new ones. The servers of today all pass. The rest will show when Apple switches over. |
| 🧪 Standby | About 1.2 % of the battery per hour with Wi-Fi and cellular on, measured over two hours without the cable. |
| 🧪 Heat and cold | iOS 6 can't read the temperature sensors of the iPhone 7, so it did nothing when the phone got hot. Now the service from iOS 10 does that job: in the heat, it dims the screen, charges more slowly and slows the chip down, and iOS 6 shows its temperature warning when it gets too much. When the battery is cold, and even more if it's almost empty then, the chip slows down as well, so that the phone doesn't suddenly switch off. Tested on a real phone with made-up temperatures, not in real heat or cold yet. |
| 🧪 Location | Found through the Wi-Fi networks around you, to within about 65 meters in our test. There is no GPS, because iOS 6 can't ask the modem of this iPhone for it. |
| ✅ Long running times | Programs used to leave memory of the kernel behind, until iOS closed apps and services after some days of use. Fixed: 12,000 program starts in a row leave nothing behind. |
| ✅ Quick while busy | iOS 6 asks the kernel for help with work that can't wait and with work in the background. The kernel of iOS 10 takes both for the same, so an app could stand still while others were busy. Fixed: on a real phone, urgent work behind 96 other tasks used to wait 1.3 seconds and now starts right away. |
| ✅ Smooth scrolling | The kernel of iOS 10 took everything on iOS 6's screen for a game. When something had been moving for more than five seconds, the processor stayed at a third of its speed, no matter how much there was to do. On a real phone, a test list with a lot to draw fell to about 42 pictures a second. Now it stays at 59. |
| 🧪 Siri | Apple's own Siri signs in and answers, with your phone's activation certificate from step 1. It knows the time, dates and jokes, and looks up most other questions in Safari. Apple's server doesn't answer questions about stocks for iOS 6 anymore. The sound of the answers was distorted. Two causes are fixed and measured, but nobody has listened to the result yet. |
| 🧪 Push notifications | With the device key from step 1, the phone connects to Apple's push service, over Wi-Fi and over mobile data. A bug in the kernel of iOS 10 was in the way. The script now repairs it at every start, which works on a real phone, too. |
| 🧪 Protection | A firewall, a stricter lock screen and more, see [Security](#security). Each part has been tested on its own on a real phone, except for the question before a new computer may connect: that has only been seen to refuse while the phone is locked. |
| ❌ Passcode | **Don't set one yet.** It works until you restart the phone. After that, no code opened the one iPhone where it was tried, most likely not even the right one. If you're locked out, see [Problems](#problems). |
| 🧪 iMessage and FaceTime | Both activate with your phone number, within a few seconds after you turn them on, and iMessage also with your Apple ID. For each of the two, the phone sends a text message to Apple, and another one about once a day to renew it. Your carrier may charge for them, so check that first, especially outside the US. Messages arrive, also the ones you send from your other Apple devices. Your number and your Apple ID renew separately, so that iMessage stays signed in. That's why messages to the iPhone's own number may be missing on your other devices. Nobody has made a FaceTime call with it yet. |
| ❌ Bluetooth headphones | [Reported](https://github.com/epf78tv/retrora1n/issues/9) to disconnect right after connecting. One known fault with AirPods is repaired: they went silent after a pause. That has only been tested in an emulator. Calls don't work over Bluetooth on this iPhone. Bluetooth is off at first, you can turn it on in **Settings > Bluetooth**. |

## What you need
- **An iPhone 7**, not the Plus. Look at **Settings > General > About > Model Number** and tap it to see the number with the A. A1660, A1779 and A1780 are `iPhone9,1` (Qualcomm modem), A1778 is `iPhone9,3` (Intel modem).
- **Its original screen.** With some replacement screens, touch [doesn't work](https://github.com/epf78tv/retrora1n/issues/3).
- **It must be your own phone, and it has to activate normally on iOS 15.** This project doesn't remove Activation Lock or a carrier lock.
- **A Mac** with 30 GB of free space and [Python](https://www.python.org/downloads/) 3.10 or newer. If Apple's command line tools are missing, macOS offers to install them when you open the menu: click **Install**. The project folder has to be on the Mac's own drive or on one formatted as APFS, not as exFAT. This was only tested on macOS 27, but older versions from about macOS 12 on should work, too.
- **A Lightning cable.** One with the older USB-A plug works best.
- **A backup of your data.** Everything on the phone is erased, and iOS 6 can't use a backup from a newer iOS.

Download the project with the green **Code** button above > **Download ZIP**, and unpack it to a place where it can stay. You need this folder every time you start the phone. If you already use an older version, read [A newer version](#a-newer-version) first. Then double-click **retrora1n.command** to open the menu. Type the number or letter you want and press **Return**: **h** explains every step, and Return alone closes the menu. If macOS blocks the file the first time, open **System Settings > Privacy & Security**, scroll down and click **Open Anyway**.

### DFU mode
Several steps ask for DFU mode. Connect the phone to the Mac, then:

1. Hold **Power** and **Volume Down** together for 8 seconds.
2. Let go of Power, but keep holding Volume Down for about 5 more seconds.

The screen stays black. If the Apple logo or a cable shows up, try again. The script notices by itself when it worked.

If Finder offers to update or restore the phone during any of the steps, click **Cancel**. Restoring erases the phone. While the script installs or starts iOS 6, Finder doesn't show any iPhone.

## 1. Save your activation files
**Do this before you install.** When an iPhone is activated, Apple makes files for this one phone. iOS 6 can't get them on its own, and installing erases them. Without them iOS 6 still runs, but the parts that need them don't:

| File | Needed for |
|---|---|
| Activation certificate | Siri |
| Modem ticket | Calls and mobile data |
| Device key | Push notifications and iMessage. The key is good for three years after the activation, then you need iOS 15 once more for a new one. |

> [!IMPORTANT]
> **Everybody has to save their own files.** They are made for one single phone, so files from someone else are useless on yours. They also identify your phone, so never upload or share them.

The phone has to run iOS 15 for this step. If it already has iOS 6, press **4** while iOS 6 is running: the script says whether the phone's files are saved already. [Go back to iOS 15](#back-to-ios-15) only if one is missing that you need, because that erases the phone.

1. Update the phone to the newest iOS 15, or restore it in Finder.
2. Put in your SIM card and set the phone up as usual, with Wi-Fi. **Skip the passcode and Touch ID.** You don't need an Apple ID, choose **Set Up Later** when it asks for one. The setup doesn't have to be finished, as long as the phone is activated.
3. Check that the carrier name and signal show up, and that a call or mobile data works.
4. If the phone has a passcode, turn it off in **Settings > Touch ID & Passcode**. If you signed in with an Apple ID, also turn off **Settings > your name > Find My > Find My iPhone**.
5. Connect the phone to the Mac, unlock it and tap **Trust**. Unplug all other iPhones and iPads.
6. Press **4** in the menu. The script checks the phone, says what is still missing, and then asks for [DFU mode](#dfu-mode).
7. The script starts iOS 15 once with a jailbreak, see below. This takes a few minutes and can need several tries.
8. The script lists what it found. The *activation certificate*, the *modem ticket* and the *device key* have to say **found**, the other lines are extras.
9. Copy the folder `inputs/phone` to a safe place, for example a USB stick. Each phone has its own folder in there. Keep it private: whoever has it can pretend to be your iPhone.

If something is missing, the script saves the rest and says what to do. Save again then, that completes it. Do it before you install, because installing erases iOS 15.

Installing puts the files back by itself, every time, but only on the phone they came from. If there are none for your phone, the script asks before it erases anything. If you ever set up iOS 15 again, save again before you install: the device key is a new one then.

**Why a jailbreak?** iOS 15 keeps the device key where only the running system can read it. So the script starts iOS 15 with [palera1n](https://github.com/palera1n/palera1n), in the mode that only lives in memory: Apple's system isn't changed, your data stays, and the next restart ends the jailbreak. If an app called palera1n shows up on the phone, leave it alone. The script downloads the official version 2.4 and checks that the file is the right one. If you don't want a jailbreak, run `python3 build.py save --without-key` in Terminal, see [Command line](#command-line). That saves the other two files without it.

## 2. Build
Press **1**. The script asks two questions and then builds iOS 6. The first time, it also downloads Apple's firmware (iOS 6.1.4 for the iPhone 5 and iOS 10.2.1 for the iPhone 7, about 3.5 GB) and the tools it needs. The questions:

- **Extra apps and features?** Yes installs all of the [extras](#extras), and No leaves iOS 6 as it is. **Customize** shows a list where you take out what you don't want: move with the arrow keys, switch with the space bar, and press Return when you're done. Decide on dark mode, the swipe and the brightness slider now. You can turn them off on the phone, but adding them later takes a new installation, which erases the phone.
- **Cellular?** Only say yes if you saved your files in step 1. It stays off until you [turn it on](#6-cellular-experimental).

If you have the firmware files already, put them into the folder `inputs/ipsw` inside the project folder before you build. Create it if it isn't there yet:
- `iPhone5,1_6.1.4_10B350_Restore.ipsw`
- `iPhone_7_10.2.1_14D27_Restore.ipsw`

To build again with other answers, press **1** again. The old file stays until the new one is finished.

## 3. Install
Press **2** and type `ERASE` to confirm.

The script asks for [DFU mode](#dfu-mode) **twice**: once to install iOS 6, and once more to prepare the storage and put your saved files back. Installing often needs several tries on this chip. That is normal, just enter DFU mode again when the script asks for it. If it stops after the first part, press **2** again. The script also shows a command that repeats only the second part, see [Command line](#command-line).

## 4. Boot
Press **3** and put the phone in [DFU mode](#dfu-mode) again. If the first try fails, the script asks you to repeat it. After a while iOS 6 appears.

You need this step after every restart, and also after the battery has run out. Until then the phone shows the recovery screen or stays black. Nothing is lost.

## 5. Set up
Go through the iOS 6 setup and join your Wi-Fi. For networks that only allow WPA3, switch the router to WPA2/WPA3 mixed mode. How to use your Apple ID is described in [Signing in with your Apple ID](#signing-in-with-your-apple-id).

Two small programs for your Mac are optional. **reminders.command** passes on your [reminders from iCloud](#reminders-from-icloud), and **messages.command** copies [older messages](#older-messages-from-your-mac) to the iPhone. You can use them at any time after the setup, and neither does anything until you open it.

SSH works over the USB cable only, with a key that the script made for you. See [Command line](#command-line).

### Extras
These are the extras from step 2.

- **Modern Safari:** today's websites in Apple's own Safari. [WebKit6](https://github.com/aronsz26/WebKit6) puts a current WebKit engine under it, and the rest of the app stays the same. Options are in **Settings > WebKit6**, also for websites in other apps. WebKit6 can send its developer a small report every day: the iPhone model, versions, free space and the number of crashes, with a random number instead of a name. In this build that's off until you turn it on in **Settings > WebKit6**. Google doesn't let you sign in with it. It needs about 120 MB.
- **Dark mode** and **Swipe to go back:** see [Everyday use](#everyday-use).
- **Brightness slider:** in the app switcher, in place of the volume slider. Double-click the Home button and swipe right twice. The volume buttons work as before.
- **Veteris:** a store with old app versions. Get YouTube and other apps there.
- **TubeReplacer:** makes the old YouTube app work.
- **GoogleFix:** Google in Safari's old engine, if you switch the new one off.
- **iCloudMailFix:** iCloud Mail and Notes. You have to add the mail account by hand, with an app-specific password. See **Settings > iCloud Mail Fix > Instructions**.
- **Retranslate, PinterestFix, FixMyFriends:** for the Google Translate, Pinterest and Find My Friends apps.

All but dark mode and the swipe are Cydia packages, so you can remove them in Cydia. To add one of the others later, use the Cydia sources `https://repo.victorlobe.me/` and `https://cydia.preloading.dev/`, or the [releases of WebKit6](https://github.com/aronsz26/WebKit6/releases). The WebKit6 from there doesn't have the two repairs of this build, and neither does an update of it. Dark mode, the swipe and the brightness slider are only in the build. Don't add tweaks that repair the App Store, Maps, Weather, Stocks or secure connections. That is built in already, and a second fix can break it.

## 6. Cellular (experimental)
This needs a build with cellular from step 2, and the files from step 1. Finish the iOS 6 setup first.

1. Connect the phone to your Mac while iOS 6 is running, and press **5** in the menu.
2. Choose what to turn on: calls, texts and mobile data, or calls and texts only. Your carrier may charge for mobile data.
3. Some carriers, mostly resellers, need their own APN for mobile data. Type it when the script asks for it, or just press Return.
4. All of this counts from the next start. The script offers to shut the phone down and start it again right away, and asks for [DFU mode](#dfu-mode) as in [step 4](#4-boot).

The same option turns everything off again.

**APN:** you can also change it on the phone, in **Settings > General > Cellular > Cellular Data Network**. It applies within a few seconds once mobile data is on. Leave the field empty to go back to your carrier's.

## Signing in with your Apple ID
iOS 6 is older than Apple's two-factor authentication. This version adds it for iCloud, Messages, FaceTime, Game Center, the App Store and iTunes:

1. Enter your Apple ID and your password and sign in, as usual.
2. Apple sends you a six-digit code. Either your other Apple device shows it after you tap **Allow**, or the iPhone asks which of your phone numbers should get it as a text message.
3. Type the code into the box on the iPhone and tap **OK**.
4. Apple may want your password once more, because iOS on this iPhone is an older version. Type it into the next box.

Each of these services signs in on its own, so you may need a code more than once. If the sign-in doesn't work during the iOS 6 setup, skip the Apple ID there and sign in later in the Settings app.

**No code?** Tap **Cancel** in the box. The iPhone then shows what else Apple offers, for example a new code or a text message. You can also get a code by hand. On an iPhone with a newer iOS, go to **Settings > your name > Sign-In & Security > Two-Factor Authentication > Get Verification Code**. On a Mac, it's the same path in System Settings.

**No box, and iOS 6 says that the password is wrong?** Then type the code directly after the password, without a space. With the password `password` and the code `123456`, you type this:

```
password123456
```

**iCloud Mail** is different, because you add it by hand as a mail account. Use an [app-specific password](https://support.apple.com/102654) for it, without a code.

## iCloud
Sign in under **Settings > iCloud**, as described [above](#signing-in-with-your-apple-id).

| Service | On iOS 6 |
|---|---|
| Contacts, Calendar | Apple's servers still offer what iOS 6 needs. |
| Mail | Works with the tweak iCloudMailFix, see [Extras](#extras). |
| Reminders | iCloud stores them in a new format that iOS 6 can't read. Your Mac can pass them on, see below. |
| Notes | Only notes that are kept in your mail account. iOS 6 can't read the new format. |
| Messages | iMessage activates, see [What works](#what-works). iOS 6 can't load older messages from iCloud, but your Mac can [copy them to the iPhone](#older-messages-from-your-mac). |
| Photo Stream, documents, backup | Switched off by Apple for iOS 6. |

### Reminders from iCloud
A small program on your Mac passes your reminders on to the iPhone, in both directions: lists, dates, repeats, places, priorities and notes. You need macOS 14 or newer, and the Mac has to use the same iCloud account.

1. Double-click **reminders.command** in the project folder. Click **Allow** when the Mac asks about your reminders.
2. On the iPhone, in the same Wi-Fi, open the address it shows in Safari.
3. Type the six-digit code and tap **Install**. Your lists appear in the Reminders app.

The iPhone syncs whenever it can reach the Mac, so leave the Mac on. Nothing goes through other servers. Subtasks, tags and attachments don't show up on the iPhone, and neither do reminders you completed more than 30 days ago. In **Settings > iCloud**, leave Reminders off, so that you don't get a second, empty list.

To connect another iPhone or to remove it, double-click **reminders.command** again. This has been tested with sample data, but not with a real iCloud account yet.

### Older messages from your Mac
This step is optional. It copies your older messages to the iPhone if the Messages app on your Mac has them, with pictures, videos and other files if you like.

1. Open **Messages** on the Mac and look whether your older messages are there. If not, turn on Messages in iCloud in **Messages > Settings > iMessage**, click **Sync Now** and wait until they are.
2. Open **Messages** on the iPhone once, and connect it to the Mac. If you have installed iOS 6 without cellular, turn on iMessage first, in **Settings > Messages** on the iPhone. Without an account, iOS 6 hides iMessage conversations.
3. Double-click **messages.command** in the project folder, or press **6** in the menu. Then type **1**. macOS doesn't let the Terminal read your messages at first: turn on **Terminal** in the settings that open, let macOS quit it, and start this step again. When you're done, turn it off again.
4. Choose how much to copy, and whether the files should come along. Leave the iPhone alone while it adds the messages.

Everything happens over the cable. Nothing is sent, and nobody else notices anything. Pictures get smaller on the way, and videos are converted if iOS 6 can't play them. The originals stay on the Mac. Reactions, stickers and games don't come along, and neither do lines like "Anna left the conversation" and groups that nobody else is in anymore. Where a file is missing, you see a note like *[Photo]*.

Often the Mac only has the newer pictures itself, and the others are in iCloud. The program tells you how many. To get them as well, click the name above a conversation on the Mac and then **Download … Attachments in iCloud**, before you copy.

You can repeat this at any time, only what is new gets copied then. But copied messages that you have deleted on the iPhone come back, too. If the cable comes off, start the same step again. If you first copied messages without their files and want these after all, remove the messages and copy them again: **2** in the same step removes the copied ones, and the iPhone's own stay. This has been tested with a real history, too.

## Everyday use
- **Restarting:** turn the phone off with the slider, enter DFU mode and press **3**. If you have to force it off, wait half a minute after your last change. The phone writes everything down for good every 30 seconds, and whenever the screen turns on or off. What came after that can get lost.
- **Home button:** choose how strong the click feels in **Settings > General > Home Button**.
- **Dark mode:** **Settings > Dark Mode**, with a switch for everything and one for each app. It keeps the textures and the shine of iOS 6. Apps in the background are closed when you switch, so they start with the new look. Websites in Safari and the pictures in designed emails stay as they are.
- **Haptics:** **Settings > Sounds**, at the end. *Keyboard Haptics* is for the keyboard and the digits of the passcode, *System Haptics* for everything else. Both are on at first. While something records sound, nothing taps, so that you don't hear it in the recording.
- **Go back:** swipe from the left edge to the right, in apps with a back button at the top. Switch it off in **Settings > Skeuse** if an app doesn't get along with it. Safari's pages aren't part of it.
- **More options** are in **Settings > Skeuse**.
- **Passcode:** don't set one yet, [it doesn't survive a restart](#what-works).
- **Keep the project folder.** `inputs` holds the files that start *your* phone, your activation files, and the key that opens the phone over the cable. Without it you have to install again.

### A newer version
Whatever helps the phone to start works as soon as you start it from the new folder. Everything else only gets onto the phone when you install it, and that erases the phone.

1. Move the folder `inputs` from the old project folder into the new one, before you open the new menu. If Finder says that there is one already, click **Replace**. Only if you have already saved files or installed iOS 6 with the new version, click **Stop** and keep the one that is there. If that one has no folder `phone` yet, or an empty one, move only `phone` out of the old `inputs` into it. The folder `ssh` has to be the one from the version that installed iOS 6 on your phone.
2. Press **4** while iOS 6 is running. The script says whether all files of your phone are saved, and what to do if one is missing. An older version didn't save the device key for push notifications and iMessage yet.
3. To install, press **1**, **2** and **3**. The script doesn't install a file that another version has built. If you use cellular, [turn it on](#6-cellular-experimental) again after that.

## Security
iOS 6 is from 2013. This build closes many of its known holes, but it can't make the phone as safe as a current iPhone.

**If someone has your phone**
- **They can read everything on it.** iOS 6 doesn't encrypt your data here, not even saved passwords, with or without a passcode. It takes a computer and some knowledge. Don't keep anything on the phone that has to stay secret. Encryption is [planned](#plans).
- **Over the cable,** a new computer only gets in after you tap **Trust** on the phone. While the phone is locked, Finder and programs like it get nothing, not even on a computer you trust. So unlock the phone before a backup or a sync begins, and for a long one set **Settings > General > Auto-Lock** to *Never*. SSH only opens with the key in the folder `inputs/ssh`. Whoever has that folder and your phone can read everything too, so never pass it on.
- **Anyone who picks it up can use it,** because [a passcode doesn't survive a restart yet](#what-works). If you set one anyway: wrong codes always count, and the lock comes back by itself if a call from there fails. In **Settings > General > Passcode Lock**, choose *Immediately*, and turn off *Siri*, *Passbook* and *Reply with Message* for the lock screen. Two things always work without the code: the camera, which only shows the pictures just taken, and calling back a missed call.
- **Never use *Erase Data* or *Erase All Content and Settings*.** They would also wipe what iOS 6 needs on this iPhone, and you'd have to install it again.

**Over the air**
- **A firewall** lets nobody open a connection to the phone, neither from the same Wi-Fi nor from the Internet. That's why syncing with iTunes over Wi-Fi, apps that receive files over Wi-Fi and the buttons on AirPlay speakers don't work. One port is open to the same Wi-Fi, for an Apple TV that fetches a video from your phone.
- **Wi-Fi:** the phone no longer joins open networks and ones with the old WEP by itself, you have to tap them. Stay away from public Wi-Fi anyway.
- **Bluetooth** is off at first. When it's on, strangers can only reach the phone while its page or the one for Personal Hotspot is open in Settings. Accessories with an app of their own, messages in the car and games over Bluetooth don't work anymore.
- The chips for Wi-Fi and Bluetooth still run software from 2016 with known holes. Turn Bluetooth off when you don't need it.

**On the Internet**
- **Websites:** the [Modern Safari](#extras) has a current engine. Mail and most other apps still use the old one. Turn off **Settings > Mail, Contacts, Calendars > Load Remote Images**.
- **Pictures and videos:** videos go through a current decoder, those from old phones too. TIFF, BMP, JPEG 2000 and raw pictures from cameras don't open anymore, because their old decoders are full of holes. Videos and passes that somebody sends you have no preview until you tap them.
- **Secure connections:** 51 old certificate authorities that Apple and Mozilla no longer trust are switched off.
- **FaceTime:** only take calls from people you know.

**Apps and passwords**
- Apps aren't locked into their own area like on a normal iPhone. A bad app or tweak can read everything and switch the lock off, so only install what you trust.
- Use an app-specific password where you can. Leave online banking and your most important passwords to another device.

## Problems
- **It stops at "Booting...":** this used to happen in about half of the starts or more, before iOS 6 is even touched. This version contains a fix. With it, all starts so far worked at the first try, but that's only five, on one phone. If it hangs anyway, look at the thin line at the lower end of the screen, enter DFU mode again and keep trying. Nothing on the phone gets lost. After three hangs, the script tries it without the fix. Those tries have no line, and push notifications and iMessage don't work then until the next normal start. The colour of the line says how far it came: none, grey, blue or orange = it hung before the kernel, green, yellow or red = the kernel was started, with a second line above it = the kernel ran into an error right away.
- **The screen is black, but the script keeps waiting for DFU mode:** the Mac's USB connection can get stuck. Unplug the cable at the Mac and plug it back in. The phone stays in DFU mode, and the script finds it right away.
- **The phone doesn't enter DFU mode:** use another cable or another port, and connect it directly instead of through a hub or display. Timing matters, so just try again.
- **It hangs while installing or booting:** a part of the process fails often on this chip. The script notices it and asks for DFU mode again. Several tries are normal.
- **The window was closed, or the Mac went off, while installing:** press **2** again, even if the script already said that part 1 is done.
- **It stops at "Checkmate!" while you save:** if nothing moves for 10 seconds, unplug the cable at the Mac and plug it back in, once. The script tells you when. This happens mostly with USB-C on newer Macs.
- **The iPhone shows "pongoOS>":** it just waits for the Mac. Leave the phone and the cable alone. If palera1n doesn't see the phone, the script starts it again by itself.
- **The jailbreak doesn't work:** enter DFU mode again when the script asks for it, it tries four times. Keep a MacBook open and unlocked. Another cable (USB-A is best), another port or restarting the Mac can help. After the fourth try, the script offers to save the activation certificate and the modem ticket without it.
- **The activation certificate or the modem ticket is missing when you save:** the phone wasn't fully activated, or it has a passcode. Start iOS 15, check that the SIM works, wait a few minutes and save again.
- **Only the device key is missing, or "iOS 15 isn't activated":** restart the phone, which ends the jailbreak. Check that iOS 15 is activated and save again.
- **"could not open the phone's storage":** the phone needs iOS 15 without a passcode.
- **The phone refuses your passcode after a restart:** that's a bug, so don't keep trying. Your data is still there: the key in `inputs/ssh` opens the phone over the cable, see [Command line](#command-line).
- **"iPhone is disabled", also after a restart:** iOS 6 does that after 11 wrong passcodes, for good. Your data is still there: the key in `inputs/ssh` opens the phone over the cable, see [Command line](#command-line).
- **Finder can't connect to the iPhone, or a sync stops:** the phone is probably locked. Unlock it, and Finder tries again by itself.
- **The phone is slow, or the screen is darker than usual:** maybe it protects itself because it's hot, or because its battery is cold. The file `/private/var/log/skeuse_heat.log` on the phone says since when, and what it limits. If the protection is wrong, you can switch it off for good. [Open the phone over the cable](#command-line) and type `launchctl unload -w /System/Library/LaunchDaemons/com.skeuse.heat.plist`.
- **An app or tweak crashes the home screen:** remove it in Cydia. Install tweaks one at a time, so you know which one it was.
- **Something else:** the logs in `inputs/ipsw/logs` say more. Before you show them to anyone, remove serial numbers, other long numbers and your Mac's user name. Please don't report problems with this fork to the original project or to Skeuse.

## Back to iOS 15
Quit the menu first, or close its window. A step that is still waiting takes the phone as soon as it's in DFU mode, before Finder can restore it.

Then connect the phone, put it in [DFU mode](#dfu-mode), open Finder, select the phone and click **Restore**. That installs the newest iOS 15 and erases iOS 6. Your saved activation files stay on the Mac.

If you want iOS 6 again after that, set up iOS 15 and save your files again first (option **4**): the device key is a new one then.

## Sharing
Please share this page, and not your finished build. The file in `out` contains Apple's software, and `inputs` holds your phone's own files. Everybody can build it for themselves with the steps above.

## Command line
The menu runs `build.py`, which you can also use directly. Open Terminal. If the menu is open there, press **Command-N** for a new window. Type `cd ` with a space after it, drag the project folder into the window and press Return. Then type one of these commands:

```sh
python3 build.py help      # explains every step
python3 build.py save      # step 1: save the phone's activation files (iOS 15)
python3 build.py build     # step 2, with --extras and --cellular as you like
python3 build.py check     # check a finished build
python3 build.py install   # step 3
python3 build.py boot      # step 4
python3 build.py cellular  # step 6
python3 build.py messages  # optional: copy older messages from this Mac
python3 build.py fix-var   # empty the phone's storage. Needs the file that iOS 6 was installed with
```

`save --without-key` saves without the jailbreak, but then the device key is missing.

`--extras` takes `all`, `none`, or a list like `dark,swipe`. Without it, a build has all of them. `python3 build.py build --help` shows the names.

`python3 build.py fetch` downloads the files for building beforehand, and `--offline` builds without a connection afterwards.

To log in to iOS 6 over the cable, run this in the project folder. It uses the key in `inputs/ssh`, which the script made for the first build. No password opens the phone, also not the well-known `alpine`:

```sh
inputs/ipsw/legacy-ios-kit/Legacy-iOS-Kit-main/bin/macos/iproxy 2222 22 -s 127.0.0.1 &
ssh -p 2222 -i inputs/ssh/iphone -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null root@127.0.0.1
```

## Plans
- Testing text messages, iMessage and FaceTime
- Encryption, so that nobody can read a phone that was lost or stolen
- Linux

## Credits
Thanks to everyone who made this project possible!

- **[epf78tv](https://github.com/epf78tv/retrora1n)** (retrora1n, the port to the iPhone 7)

### Skeuse contributors
- KiwiOnGit
- erhoof
- nickshanks347
- TJDownchurch

### Tools
- turdus_merula team (turdusra1n)
- checkra1n team and downstream contributors (pongoOS)
- palera1n team (palera1n)
- LukeZGD (Legacy iOS Kit)
- libimobiledevice (irecovery, ideviceinfo, idevicediagnostics, iproxy)
- axi0mX (checkm8)
- Dane Bentley (ios6-airpods-fix), who found the two faults with AirPods
- [FFmpeg](https://ffmpeg.org) (the decoder for videos, licensed under LGPL 2.1 or later), in KiwiOnGit's frame for iOS 6
- Jay “Saurik” Freeman (Cydia, and Substrate)

### Skeuse Extras
- Victor Lobe (Veteris)
- Karen “akemi” (AppSync Unified)

### Tweaks
- Victor Lobe (Veteris, iCloudMailFix, GoogleFix, FixMyFriends, PinterestFix)
- Preloading (TubeReplacer, Retranslate)
- SpaceSaver2000-1 (Retranslate)
- aronsz26 (WebKit6), and sqmrak and contributors (Yozora, which it's based on)

## License
[GPL-2.0](LICENSE), like the original project. The code from Skeuse is Copyright (C) 2026 KiwiOnGit and contributors, licensed under GPL-2.0 or any later version. Everything here comes without warranty. Not affiliated with Apple.

## AI usage
The original project and this fork are made with the help of AI. What has been tested on a real phone is listed under [What works](#what-works).
