# Text tables (`Specs/metastrings.xml`, `Lang/<language>/*.xml`, `Strings/*.xml`)

The interface's texts by id (`ID_TOOLTIP_PAUSE` → "Pause"). Read by
`codec::legacy::load_string_tables` into `model::StringTable`. Base game: 2,053 texts;
with BFERF 4,417.

## Manifest: `Specs/metastrings.xml`

```xml
<meta>
  <file name="lang:gui.xml"/>
  <file name="lang:tooltips.xml"/>
  ...
</meta>
```

- Lists the tables in load order; a later table's entry replaces an earlier one with the
  same id. **likely** (mods append their own tables and override ids)
- `lang:` is the language folder: `Lang/<language>/` (`us` for 911: First Responders, the
  only language of that release). **confirmed** for `us`
- Mods replace the manifest and add their own tables with `mod:` paths (BFERF:
  `mod:Strings/*.xml`). **confirmed**
- The base manifest names `lang:credits.xml`, which does not exist, and one table twice;
  both are harmless. **confirmed**

## Tables

```xml
<strings>
  <string name="ID_TOOLTIP_PAUSE">Pause</string>
</strings>
```

- UTF-16LE XML like the other game XML. **confirmed**
- `name` is the id; the element's text is the text. **confirmed**
- An interface attribute (`text`, `tooltip`) that is not an id is shown as written.
  **likely**
