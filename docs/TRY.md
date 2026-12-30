# Trying a new version, in ten minutes

For somebody with the T-Embed in the hand. Everything here was made and tested on a computer, so the first try on a real one is worth a careful look.

**1. Install it.** Open the [build](https://github.com/elikenemore/t-kit/actions) you want, download **firmware** at the bottom and unzip it. On the phone page of the T-Embed: **Firmware**, then **Update**, and pick `firmware.bin`. Your settings stay. If something is wrong afterwards, install the [last release](https://github.com/elikenemore/t-kit/releases/latest) the same way.

**2. Let it check itself.** Open [`pc/room.html`](../pc/room.html) in Chrome or Edge, plug the T-Embed in, press **Connect** and then **Check the T-Embed**. It takes two minutes. **Copy the result** puts it on the clipboard. Lines that start with *Look* are worth telling.

**3. Without a sensor**

| Do this | You should see |
|---|---|
| Turn the knob slowly on the home screen, then fast | One click is one app, never two |
| Open **Room** | The warmth inside the case as a big number, and how to plug in a sensor |
| Open **Battery**, turn once | A curve that starts now, and yesterday's when you come back tomorrow |
| **Settings**, spin the knob | It scrolls smoothly, and nothing sticks out under the title |
| **Clock**: start the timer, go to another app | It rings there too |
| **Settings**, darker screen at night: on | After 10 PM the screen is darker |

**4. With a sensor.** Plug it into the socket on the side nearer to the knob. If nothing shows up after ten seconds, try the other one.

| Do this | You should see |
|---|---|
| **Room**, turn to the last page | The name of the sensor with a green dot |
| Pull the plug, wait, plug it in again | It goes, and comes back by itself within ten seconds |
| Breathe on it | Humidity goes up at once, and the small curve with it |
| **Height**, click, walk up a stair | About ten feet for each floor, with an air pressure sensor |
| Leave it on beside your bed | The page **Last night** in the morning |

**5. Last, because it is the newest part:** hold the knob in Room, turn **Measure while it sleeps** on, and put the T-Embed to sleep for an hour. When you wake it, the history should have a value for every 15 minutes. If it starts by itself or stays dark, press the side button, and turn that off again.
