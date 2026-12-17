# HexBoard Advanced case

`case/HexBoard Advanced Case.FCStd` is the editable model (made with FreeCAD
1.1). The STL files are exported from it, in millimeters:

| File | Part |
| --- | --- |
| `Top Frame.stl` | Top of the case, with the openings for the keys, display and joystick |
| `Mid Frame.stl` | The frame that holds the keys, between the top and the circuit board |
| `Back Cover.stl` | Bottom of the case, with the openings for the jacks and buttons |
| `Battery Cover.stl` | Cover over the battery |
| `Button.stl` | Push button |
| `Joystick Cap.stl` | Cap for the joystick |
| `Speaker Grille.stl` | Grille over the speaker |
| `Speaker Grille Jig.stl` | Jig for the speaker grille |

In the model, start with **Frame Parameters** for clearances, thicknesses and
key spacing. `PCB_Blank` is a plain stand-in for the circuit board with its
outline and mounting holes, so check the fit of anything near the board against
your own HexBoard. The battery and the display (Waveshare's model) are there for reference.

License: [CC BY-NC-SA 4.0](LICENSE.md), noncommercial use only.
