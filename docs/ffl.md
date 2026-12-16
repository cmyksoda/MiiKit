# FFL: drawing Miis as the Wii U and 3DS do

`ffl/` is an experiment: a renderer for the Wii U's face library, FFL, written in plain C so the same files build for the Wii, the Wii U and a PC. The goal is for MiiKit to draw Miis for both sides: RFL's look on the Wii (`miidraw.c`) and FFL's look from a Wii U Mii or a Wii Mii.

It reads the user's own `FFLResHigh.dat`, converts a Mii to FFL's character info, places the head's shapes the way FFL does, composites the face and skin textures, and draws the result on the CPU into RGBA pixels, lit the way Mii Maker lights Miis.

It was first run against a real `FFLResHigh.dat` on December 16, 2026, drawing five Wii U Miis that were then compared with Mii Maker on the same console. The checks in `ffl/test` use made-up data, not Nintendo's.

## Status

### Works (checked by `ffl/test`)

- **Wii Miis to FFL** (`ffl_charinfo_from_rfl`): the same part numbers, the Wii's face feature split into wrinkles and makeup as FFL splits it, and the newer vertical scales at 3.
- **Wii U and 3DS Miis to FFL** (`ffl_charinfo_from_ver3`): `.ffsd`, `.cfsd`, `.3dsmii` and QR data (little-endian), and records straight from `FFL_ODB.dat` (big-endian). For 5,000 random Wii Miis, converting them directly and converting them through GodModeU's separately written Ver3 packer gave identical results.
- **Reading the resource**: the header, the parts tables, parts stored as is or packed with zlib, and a corrupted part reported as an error rather than a crash.
- **GX2 detiling**: 2D thin1 and 1D thin1, at 8, 16 and 32 bits a pixel. Every pixel lands on its own bytes inside the surface at many sizes, and a few addresses were worked out by hand.
- **Shapes**: positions, 10-10-10 normals, texture coordinates, colors, indices, bounding box and transform.
- **Building a Mii**: hair, forehead and cap placed at the face's hair position and mirrored for a flipped part, the nose and glasses scaled and moved from the face center, beards as shapes or drawn on the skin, all 19 expressions, and FFL's colors.
- **The face texture**: eyes, eyebrows, mouth, mustache and mole placed, rotated and colored with FFL's numbers, in FFL's two passes.
- **Drawing**: a z-buffered, 2x2 supersampled CPU renderer (one sample a pixel with `ffl_view.fast`, for a quick draft) with perspective-correct textures, FFL's culling, opaque parts first and see-through ones blended over them. Textures are sampled mirrored, as FFL samples them, so the skin texture (half the face) covers the whole face. The camera turns and frames the whole head or just the face.
- **Busts** (`fflbust.h`): the head on the Mii Channel's body from MiiKit's `miibody.c`, posed, and sized by the Mii's height and build. Body and head share one depth buffer, so long hair falls behind the shoulders. FFL's heads have the Wii's size and origin, so the head sits on the head bone where `miidraw.c` puts a Wii head. The shirt is the favorite color and the trousers are gray, lit with FFL-Testing's body materials. The checks cover the shared depth buffer and moving the head; the bust itself was checked with the Mii Channel's own body files.

The checks run under AddressSanitizer and UndefinedBehaviorSanitizer without a complaint.

### Matches Mii Maker (checked with a real `FFLResHigh.dat`)

- Textures come out clean, so the detiling is right.
- The face texture sits upright on the face and the eyes aren't mirrored.
- No hair parts go missing, so the culling is the right way around.
- Hair shapes and colors, freckles, glasses, tinted sunglasses and eye colors look as they do in Mii Maker.
- The lighting is Nintendo's sample shader for FFL, with its light, each part's material, the rim light and the hair's sheen along its tangents. Iwata's skin comes out within about 10 levels of Mii Maker's on his forehead and cheeks.

### Not done yet

- **A GPU path.** There's no GX (Wii) or GX2 (Wii U) drawing yet, only the CPU renderer. The model it builds (placed shapes, textures, modes and colors) is meant to be handed to `miidraw.c` on the Wii, or to a GX2 shader on the Wii U, next.
- **Hats.** FFL's second hair model (hair 2, cap 2, forehead 2), used under hats, isn't wired up.
- **The sRGB color set.**
- **The Wii U's own body models.** Busts use the Mii Channel's body from the Wii side.

### Not yet seen next to Mii Maker

- **Expressions other than the neutral face.** All 19 draw. How far each eye turns and how short eyes and mouths may get were checked line by line against the FFL decompilation, but not yet against a Mii Maker capture.
- **Glasses with the head turned.** FFL's glasses are one flat card in front of the face, and they turn as one here from -60 to 60 degrees with both lenses mirrored.

## Getting FFLResHigh.dat

FFLResHigh.dat is Nintendo's, so it can't be shipped with an app or put in this repository. Users copy it from their own Wii U. It's in the system title `0005001B-10056000`:

```
/vol/storage_mlc01/sys/title/0005001b/10056000/content/FFLResHigh.dat
```

On the Wii, an app would read it from `sd:/mii/FFLResHigh.dat`, next to the files MiiKit already looks for there. `FFLResMiddle.dat`, the smaller one, has the same layout.

## Using it

```c
#include "miiffl.h"

ffl_res *res;
ffl_charinfo ci;
ffl_model model;
uint8_t raw[MII_SIZE];               /* a Wii Mii, from mii_pack() */

ffl_res_open_file(&res, "sd:/mii/FFLResHigh.dat");
ffl_charinfo_from_rfl(raw, &ci);
ffl_model_build(res, &ci, FFL_EXPR_SMILE, 512, &model);

uint8_t *px = calloc(256 * 256, 4);  /* cleared: the Mii is drawn over it */
ffl_render(&model, NULL, 256, 256, px);

ffl_model_free(&model);
ffl_res_close(res);
```

For head and shoulders, add `ffl_bust.c` and MiiKit's `mii.c`, `miidraw.c` and `miibody.c` (with `-DMII_NO_OGC` away from the Wii), and give it one of the Mii Channel's bodies:

```c
#include "fflbust.h"

mii_body body;
mii_pose pose = { 0 };
mii_body_load(&body, "sd:/mii/maleBody.brres");   /* or mii_bodies_load_nand() on the Wii */
pose.anim = 1 + mii_body_anim(&body, "bodyWait");
ffl_render_bust(&model, &body, &pose, 0, 192, 192, px);
mii_body_free(&body);
```

Every call returns `FFL_OK` (0) or a negative error; `ffl_strerror()` says what it means. `ffl_res_open()` takes a read callback for reading from the NAND or a disc, so the 20-odd MB file never has to be in memory.

## On a PC

```
make -C ffl test
make -C ffl fflrender
./ffl/fflrender FFLResHigh.dat my.mii mii.png 512 1        # smiling
./ffl/fflrender FFLResHigh.dat --face my.mii face.png       # the face texture alone
./ffl/fflrender FFLResHigh.dat --bust maleBody.brres my.mii bust.png 256   # head and shoulders
./ffl/fflrender FFLResHigh.dat --tex eye 0 eye0.png         # one texture, to check the detiling
```

`--tex` is the first thing to try with a real file. If an eye comes out scrambled in a pattern of blocks, the detiling is wrong; if it's clean, the rest can be checked piece by piece.

## License and credits

`ffl/` is CC0, like the rest of MiiKit. Everything in it was written for MiiKit. No code from the projects below is copied, only what was learned from reading them.

- The layout of FFLResHigh.dat was learned from AboodXD's FFLResource.py.
- The GX2 detiling is AMD's addrlib method, with ninTexUtils (AboodXD) read as a reference.
- FFL's numbers, colors and steps were taken from reading the FFL decompilation ([aboood40091/ffl](https://github.com/aboood40091/ffl)).
- The light and materials are those of Nintendo's sample shader for FFL, as [aboood40091/FFL-Testing](https://github.com/aboood40091/FFL-Testing) ports it.
