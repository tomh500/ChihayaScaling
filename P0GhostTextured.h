// 仅精确取证输入。前景带明暗渐变、局部纹理、16点覆盖AA与微小光照变化。
static std::vector<UINT> p0GhostTexturedPixels(int w, int h, double cx, int u, double time,
                                              std::vector<float> *coverage = nullptr, double vertical = 0) {
    std::vector<UINT> pixels(size_t(w) * h);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            int wx = x + u;
            UINT z = UINT(wx / 67) * 73856093u ^ UINT(y / 43) * 19349663u;
            z ^= z >> 13;
            int gray = 40 + int(z % 112);
            if (wx % 67 < 3 || y % 43 < 3) {
                gray = 16;
            }
            double pole = 568 + 24 * time;
            if (x >= pole - 5 && x < pole + 5 && y >= 100 && y <= 440) {
                gray = 148;
            }
            pixels[size_t(y) * w + x] = 0xff000000 | UINT(gray) * 0x010101;
        }
    }
    if (coverage) {
        coverage->assign(pixels.size(), 0);
    }
    for (int y = int(std::floor(202 + vertical)); y < int(std::ceil(423 + vertical)); ++y) {
        for (int x = int(std::floor(cx - 23)); x < int(std::ceil(cx + 24)); ++x) {
            int gray = pixels[size_t(y) * w + x] & 255;
            double sum[3]{};
            int hits = 0;
            for (int sy = 0; sy < 4; ++sy) {
                for (int sx = 0; sx < 4; ++sx) {
                    double lx = x - cx + (sx + .5) / 4 - .5;
                    double ly = y - vertical + (sy + .5) / 4 - .5;
                    double radius = lx * lx + (ly - 220) * (ly - 220);
                    bool body = ly >= 236 && ly <= 420 && std::abs(lx) <= 20 - .02 * (ly - 236);
                    bool outer = radius <= 196;
                    bool inner = radius <= 144;
                    int noise = (int(std::floor((lx + 24) / 3)) * 17 +
                                 int(std::floor((ly - 200) / 4)) * 29) % 19 - 9;
                    double light = .85 + .2 * (ly - 202) / 221;
                    double rgb[] = {double(gray), double(gray), double(gray)};
                    if (body) {
                        rgb[0] = (64 + noise) * light;
                        rgb[1] = (72 + .5 * noise) * light;
                        rgb[2] = (144 + noise) * light;
                    }
                    if (outer) {
                        rgb[0] = 2.55;
                        rgb[1] = 2.55;
                        rgb[2] = 2.55;
                    }
                    if (inner) {
                        rgb[0] = 235 + noise;
                        rgb[1] = 205 + noise;
                        rgb[2] = 35 + .25 * noise;
                    }
                    if (body || outer) {
                        ++hits;
                        for (int c = 0; c < 3; ++c) {
                            rgb[c] = std::clamp(rgb[c] * (1 + .01 * time), 0., 255.);
                        }
                    }
                    for (int c = 0; c < 3; ++c) {
                        sum[c] += rgb[c];
                    }
                }
            }
            UINT rgb = 0xff000000;
            for (int c = 0; c < 3; ++c) {
                rgb |= UINT(std::round(sum[c] / 16)) << (8 * (2 - c));
            }
            pixels[size_t(y) * w + x] = rgb;
            if (coverage) {
                (*coverage)[size_t(y) * w + x] = float(hits) / 16;
            }
        }
    }
    return pixels;
}
