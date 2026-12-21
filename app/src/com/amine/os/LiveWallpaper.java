package com.amine.os;

import android.service.wallpaper.WallpaperService;

/** AMINE OS live wallpaper — a never-ending gold-particle animation (AmineEngine). */
public class LiveWallpaper extends WallpaperService {
    @Override public Engine onCreateEngine() { return new AmineEngine(this); }
}
