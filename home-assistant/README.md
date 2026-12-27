# Smart Home for Home Assistant

Adds the shutters and lights of your Smart Home account to Home Assistant. Open, close, stop, set a position, switch a light, and see every change as it happens, also when somebody uses the app, the remote control or the wall buttons.

Needs Home Assistant 2026.11 or newer.

## Install

1. In Home Assistant: **Settings → Marketplace → Add from link**, enter `ashrafatshy7/ha-smarthome`, then open it and select **Install**.
2. **Settings → Devices & services → Add integration → Smart Home**.
3. Enter the e-mail and password of the Smart Home app.

All controllers of the account appear by themselves, and so do those you add or remove in the app later. A controller can have shutters, lights or both. Adding a controller to the account, names and travel times are done in the app.

## Good to know

- The position is calculated from the travel time. After a power cut it can be unknown until the shutter has run to an end once; Home Assistant then shows *Unknown*, and all buttons work.
- A light is off after a power cut, and after every restart of its controller.
- A shutter or light is *unavailable* while its controller or the server has no connection. A command that could not be delivered is not sent again later.
- When a controller gets another shutter or light, it appears by itself. One that the controller no longer has stays as *unavailable*, also when its number is now a light instead of a shutter. After the next start of Home Assistant you can delete it in its settings.
- To end the access of Home Assistant, delete the integration's entry, or change your password in the app.

## The order on the screen

A controller has an order of its own, for example shutter, light, shutter; the app shows it. The integration adds the shutters in this order, and the lights in this order. More is not in its hands: shutters and lights are two different kinds of entity in Home Assistant, and the pages that Home Assistant makes by itself, such as the page of a device, sort by name or by kind.

For the exact order, put an *Entities* card on a dashboard of your own and list them the way you want them. They stay like that:

```yaml
type: entities
entities:
  - cover.living_room_shutter_1
  - light.living_room_light_3
  - cover.living_room_shutter_2
```

## Your data

- The password is used once, to sign in. Home Assistant stores the e-mail, the server address and a token that is replaced all the time and can be cancelled.
- The integration only talks to the Smart Home server, always encrypted, with the rights of your own account.
- This repository contains no passwords, keys or private addresses, and the integration needs none.

## Development

The server address in the sign-in form is the production server. To test with another server, enter its address there; it must start with `https://`. Do not write it into the code.

```bash
pip install pytest-homeassistant-custom-component
pytest
```

The tests run the integration in a real Home Assistant against a stand-in for the server. `tests/test_public.py` fails when a secret or an unknown address gets into this folder.
