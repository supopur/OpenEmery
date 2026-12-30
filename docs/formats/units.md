# Units that can be called (`Units/**/unit.xml`, `Specs/portraits.xml`)

The vehicles and personnel the vehicle list offers, with prices and pictures. Read by
`codec::legacy::load_unit_catalog` into `model::UnitCatalog`. Base game: 42 units;
with BFERF 234.

## Folders

`Units/<Vehicles|Personnel>/<Ambulance|Fire Department|Police|TEC>/<NNNName>/`

- One folder per unit; the list shows them in folder name order (the folders start with
  numbers). **likely**
- The service folder gives the vehicle list tab: fire, police, ambulance, technical
  (`TEC`, the base game's THW tab). **confirmed** for the names
- BFERF adds many folders (e.g. `01Leitstelle1_RD01`, `30_6_45_1`) and overrides some
  base ones (`020RTW`). **confirmed**

Pictures in the folder:

| File | What | Confidence |
|---|---|---|
| `browser_on/ov/cl/dis.dds` | the list button: normal, under the pointer, pressed, not available | likely |
| `big.dds` | the selected unit's portrait (vehicles) | likely |
| `big_<variant>.dds`, `browser_<variant>_<state>.dds` | persons, per look (`male`, `fem_up`, …) | likely |
| `icon_*.dds` | small icons; persons: `icon_<variant>_<state>` | likely |
| `portr_<variant>_<state>.dds` | persons: the picture in a vehicle's seat cell, with a slot at the right for the health bar | likely |

`Specs/vehicles.xml` names `UI/Game/vehicleimg`, which does not exist; the pictures come
from the unit folders. **confirmed**

## `unit.xml`

```xml
<unit id="LF">
  <campaign>…</campaign>
  <freeplay>
    <missions value="1">
      <prototype name="mod:Prototypes/Vehicles/…/lf.e4p"/>   <!-- or <prototypes><prototype name level/>… -->
      <price value="2500"/>
      <count value="3"/>
      <space value="6"/>
    </missions>
  </freeplay>
</unit>
```

| Field | Meaning | Confidence |
|---|---|---|
| `id` | the unit's name, used by `portraits.xml` | confirmed |
| `freeplay/missions/prototype` | what is called in free play; a `<prototypes>` list has one per upgrade `level` (OpenEmery takes the first) | likely |
| `price` | cost | likely |
| `count` | how many can be called at once | likely |
| `sendmode` | 2 on the LF in campaign and free play (confirmed). Both dispatch buttons request a target in OpenEmery. Other values keep ordinary dispatch. | likely |
| `space` | crew seats | likely |
| `loadspace` | separate transport places for passengers such as patients, prisoners or animals | likely |
| `campaign/missions@value` | space-separated mission indices using `campaign.xml` index, independent of play order | likely |

## `Specs/portraits.xml`

```xml
<portraits>
  <portrait prototype="mod:Prototypes/Persons/…/doctor.e4p" unit="DOCTOR" big="male" text="ID_…"/>
</portraits>
```

Maps a prototype to its unit, the person's picture variant (`big`) and a name text id.
Used for the selected unit's portrait and name. **likely**

`text` is written without the `ID_PORTRAIT_` its entry in the text tables has: `text="DLK_1"` is
`ID_PORTRAIT_DLK_1`. **confirmed** (base game, LA, BFERF, KH). We also accept a full id, then try
`ID_NAME_<unit>`, then show it as written (ours).

The base list does not name `paramedic_single.e4p`, the on-foot half of a team; we give an
unlisted `..._single` or `..._tut` prototype the plain person's entry (ours).

## Campaign dispatch

Both the HUD and the server use the first matching campaign entry for a positive
mission index. An explicit empty list offers the unit in no mission. A unit with
no campaign section keeps its free play entry for mod compatibility. The base
water bomber has a different campaign price, and the vehicle and crew lists
change between missions. The catalogue takes the first listed prototype until
campaign upgrades are supported.
