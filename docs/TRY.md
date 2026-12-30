# Trying a new version, in ten minutes

For somebody with the T-Embed in the hand. Everything here was made and tested on a computer, so the first try on a real one is worth a careful look.

**1. Install it.** Open the [build](https://github.com/elikenemore/t-kit/actions) you want, download **firmware** at the bottom and unzip it. On the phone page of the T-Embed: **Firmware**, then **Update**, and pick `firmware.bin`. Your settings stay. Leave it on for half a minute afterwards: a restart in the first 20 seconds brings the old version back. If something is wrong afterwards, install the [last release](https://github.com/elikenemore/t-kit/releases/latest) the same way.

Once a version from after 2.5.1 is on it, the cable is enough: **New version** in [`pc/room.html`](../pc/room.html). **Apps and backup** there can save a backup first.

Going back to an older version starts the history of Room afresh, so save a backup before that.

**2. Let it check itself.** Open [`pc/room.html`](../pc/room.html) in Chrome or Edge, plug the T-Embed in, press **Connect** and then **Check the T-Embed**. It takes two minutes. **Copy the result** puts it on the clipboard. Lines that start with *Look* are worth telling.

**3. Without a sensor**

| Do this | You should see |
|---|---|
| Turn the knob slowly on the home screen, then fast | One click is one app, never two |
| Open **Room** | The warmth inside the case as a big number, and how to plug in a sensor |
| **Room**, hold the knob, **Listen how loud it is**, turn it on | After a few seconds a number in dB beside the warmth. Clap for a while: it goes up. In a quiet room it goes down again |
| Then open **Sound**, Sound level | It works as always |
| Open **Today** | A few lines that are true right now. Press one: the page opens where it comes from |
| Open **Battery**, turn once | A curve that starts now, and yesterday's when you come back tomorrow |
| Turn to **Last charges**, after charging and pulling the cable out | The charge is in the list, two minutes later |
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

**5. Over the cable.** In `pc/room.html`, with the T-Embed plugged in and connected.

| Do this | You should see |
|---|---|
| **Apps and backup**, **Save a backup** | A file in your downloads, and what is in it |
| Change the brightness, set another alarm, then **Bring back** that file, tick **Settings** and **Clock** | The T-Embed restarts once, the page connects again, and both are as before |
| **Bring back** again, tick **History of Room** | The same graph as before, with a short gap for the restart |
| **New version**, choose the same `firmware.bin` once more, **Install** | A number up to 100 on both screens, a restart, and after about 20 seconds "Done" |
| The same, but pull the cable out in the middle | The T-Embed goes on with the old version after half a minute, and the page says that nothing changed |

**6. Last, because it is the newest part:** hold the knob in Room, turn **Measure while it sleeps** on, and put the T-Embed to sleep for an hour. When you wake it, the history should have a value for every 15 minutes. If it starts by itself or stays dark, press the side button, and turn that off again.
