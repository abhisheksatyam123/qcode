# Research notes: paper texture + ink on screen (sources fetched 2026-12-18, raw HTML in research/)

## Paper texture without image files
- SVG `<feTurbulence>` "creates an image using the Perlin turbulence function" (MDN feTurbulence).
- `stitchTiles="stitch"` makes the browser adjust the base frequency so the tile holds a whole number of
  noise tiles, i.e. the texture repeats with no visible seam (MDN stitchTiles).
- CSS-Tricks "Grainy Gradients" (Jimmy Chion, 2021): noise from
  `<feTurbulence type='fractalNoise' baseFrequency='0.65' numOctaves='3' stitchTiles='stitch'/>` in an SVG used as a CSS
  background, then contrast/brightness filters and `mix-blend-mode: multiply` to blend it into colour.
- `<feDiffuseLighting>` "lights an image using the alpha channel as a bump map" (MDN): low-frequency noise lit this
  way gives an embossed, fibrous paper surface.
=> Everything is an inline SVG data URI: no binary asset, works offline on the LAN, a few hundred bytes.

## Ink colours
- Iron gall ink (classic writing ink): "A well-prepared ink would gradually darken to an intense purplish black."
  (Wikipedia, Iron gall ink) -> body text = blue/purplish black, not pure black.
- Prussian blue: hex #003153; "about 12,000 tonnes ... produced annually for use in black and bluish inks" and the
  traditional blue of blueprints (Wikipedia, Prussian blue) -> headings.
- Sepia: hex #704214; "Sepia ink was commonly used for writing in Greco-Roman civilization" (Wikipedia, Sepia) -> types / inline code.
- Other inks are conventions, not from sources: red correction ink (keywords), green ink (strings), violet (numbers),
  royal blue (functions, links, the user's own messages), graphite pencil (comments).
