"""Deterministic virtual optics test. A wind farm at sunset, sampled as RGGB."""
import numpy as np


def coast(count, ev=0):
    """One rotor period (three identical blades). Lens FOV is a model, not calibration."""
    y, x = np.mgrid[0:240, 0:704].astype(np.float32)
    x = (x + .5 - 352) / 480
    y = (156 - (y + .5)) / 240
    sun = np.hypot(x - .307, y - .178)
    altitude = np.clip(y / .70, 0, 1)[..., None]
    sky = (1-altitude) * [255, 157, 98] + altitude * [34, 63, 117]
    sky += np.exp(-sun[..., None] * 6) * [104, 93, 43]
    sky += np.clip((.064 - sun[..., None]) * 800, 0, 1) * [90, 130, 127]
    # Anisotropic high clouds and receding ridgelines.
    def noise(x, y):
        n = np.zeros_like(x)
        for i in range(6):
            n += np.sin(x*2**i + i*3.3) * np.cos(y*1.91**i + i*1.6) / (1.75**i)
        return n

    cloud = noise(x*7, y*44 + np.sin(x*4))
    sky += (np.maximum(0, cloud-.4) * altitude[..., 0])[..., None] * [52, 23, 6]
    for i, ink in enumerate(([176, 106, 105], [111, 77, 100], [57, 56, 82], [30, 40, 61])):
        ridge = (.051 + .19*(x-.24)**2 + .056*noise(10*x+6*i, i*1.5)) * (1-.19*i)
        sky[y < ridge] = ink

    def tower(rgb, xx, yy, cx, depth, angle):
        # Pinhole projection of a tapered tower and three blades yawed into the wind.
        h = .33 / depth
        dx, dy = xx - cx, yy - h
        radius = .28 / depth
        width = (.005 - .004*dy/h)/depth
        body = (abs(dx) < width) & (dy < 0)
        rgb[body] = [26, 35, 53]
        rgb[body & (dx > width*.53)] = [135, 85, 75]
        for blade in range(3):
            a = angle + (np.pi*2/3)*blade
            # Undo perspective foreshortening of the rotor plane, then test blade chord.
            side = dx / (.91 + dx*.38)
            radial = (dy*np.cos(a) + side*np.sin(a)) / radius
            along = (dy*np.sin(a) - side*np.cos(a)) / radius
            chord = .009 + .042 * np.minimum(4*radial, 1-radial)
            cut = np.abs(along - .04*radial**2) < chord
            rgb[cut & (radial > 0) & (radial < 1)] = [29, 33, 49]
        rgb[dx*dx+dy*dy < (.013/depth)**2] = [20, 29, 43]

    for index in range(count):
        phase = index * 2*np.pi/count
        rgb = sky.copy()
        for j, (cx, depth) in enumerate(((-.65, 2.8), (-.5, 1.7), (-.25, 1), (.038, 1.56),
                                         (.19, 2.5), (.47, 3.4), (.6, 2.45))):
            tower(rgb, x, y, cx, depth, .38 + 1.7*j + phase/3)
        # Mirror the sky and rotors across a water plane. Sample travelling waves in
        # perspective, increasing reflection distortion towards the foreground.
        sea = y < 0
        z = .10 / np.maximum(-y, .01)
        swell = noise(x*z*31 + .9*np.sin(phase), 27*z - .7*np.cos(phase))
        r = np.clip((156 + 174*y + 25*y*swell).astype(int), 0, 155)
        c = np.clip((352 + 480*x + 26*y*swell).astype(int), 0, 703)
        reflected = rgb[r, c]
        water = reflected * [.46, .49, .61] + [6, 23, 41]
        water += (np.exp(-((x-.307 + y*swell*.28)/.065)**2) *
                  np.maximum(0, .54+swell))[..., None] * [215, 134, 45]
        rgb[sea] = water[sea]
        # Off-axis light falloff and a simple display-referred virtual ADC.
        rgb *= (2**(ev/2.2) * (1 - .18*(x*x+(y-.15)**2)))[..., None]
        mosaic = np.empty(x.shape, dtype=np.uint8)
        for i, j, channel in ((0, 0, 0), (0, 1, 1), (1, 0, 1), (1, 1, 2)):
            mosaic[i::2, j::2] = rgb[i::2, j::2, channel].clip(0, 255)
        yield mosaic.tobytes()
