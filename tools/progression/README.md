# tools/progression

The Olympus item and recipe catalogue (ADR-015, `docs/olympus/`).

- `data.py` -- the source: raw materials with their harvest gates, boss
  drops, recipes and foods. Edit this.
- `validate.py` -- checks that every item is reachable from an empty
  inventory, that no recipe uses a later-tier item or station, that
  nothing gathered or processed goes unused, and reports what stays
  reachable without each boss (the gate-leak report).
- `render.py` -- writes the JSON drafts, a CSV and `catalogue.md`.

```
python3 tools/progression/validate.py tools/progression
python3 tools/progression/render.py tools/progression /tmp/catalogue
cp /tmp/catalogue/items.draft.json /tmp/catalogue/recipes.draft.json game/data/drafts/
cp /tmp/catalogue/catalogue.md docs/olympus/catalogue.md
```

The drafts are not loaded by the engine. They are merged into
`game/data/items.json` and `recipes.json` a tier at a time, converting to
the existing `food` and `tool` blocks; once that happens the JSON becomes
the source and the checker moves to reading it.
