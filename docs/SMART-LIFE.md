# Smart Life lights, plugs and fireplaces

Many Wi-Fi lights, LED strips, plugs and electric fireplaces are made with Tuya's parts and set up in the app **Smart Life** or **Tuya Smart**, whatever the name on the box says. T-Kit can control them directly at home, with every color and setting the device has, even ones its own app does not show well.

Each device has a secret key that only the maker's website gives out. You fetch it once. That takes about ten minutes and is easiest on a computer.

## Once

1. Set the light up in the Smart Life app with a real account, not as a guest. The app has to show it as online, and it has to be on the same Wi-Fi as the T-Embed.
2. Open [iot.tuya.com](https://iot.tuya.com) and make a free account. If it asks for an account type, choose **Skip this step**.
3. Choose **Cloud**, **Development**, **Create Cloud Project**. The industry does not matter. Pick **Smart Home** as the development method and the data center for where you live (USA: usually Western America). Leave **IoT Core** and **Authorization** on in the list of services.
4. In the project open **Devices**, **Link App Account**, **Add App Account**. A square code shows up. Scan it in the Smart Life app: **Me**, then the scan button at the top right. Choose **Automatic** and **Read Only**. T-Kit does not need more, because it talks to the light at home and not through this site.
5. Your devices should now be listed there. If not, the data center is the wrong one: pick another.
6. Under **Overview** copy the **Access ID** and the **Access Secret**.
7. On T-Kit's phone page open **Remotes**, **Smart home**, **Add Smart Life lights** and paste both.

The lights then show up in **Smart home** on the T-Embed. Open one and choose **All settings** to see everything it can do.

## Good to know

- After this the lights work without the site and without the internet. You need the site again only for new lights, or after you set one up again in the app, because that changes its key.
- The free plan is for private use. Its trial of IoT Core ends after about a month and can be extended on the site for free. Lights that T-Kit already knows keep working when it has ended.
- Did you change your router or your Wi-Fi password? Then the light is probably still looking for the old one, and the app shows it as offline. Put it on the new Wi-Fi in the app first. These devices need 2.4 GHz Wi-Fi.
- T-Kit can tell whether a light has lost its Wi-Fi: open **Bluetooth** on the T-Embed and look for a device named TUYA or TY. Its details say "Set up, but offline now", and **Find it** shows which one it is.
- If a light does not answer, close the Smart Life app. Many of these devices talk to only one at a time.
- Devices that only use Bluetooth or Zigbee cannot be reached this way.
- The keys are kept on the T-Embed and never shown.

To try it without a real light, run a pretend fireplace on a computer in the same Wi-Fi: `uv run --with tinytuya tools/mocks/house.py --only tuya --tuya 3.4`
