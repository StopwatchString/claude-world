#!/bin/sh
# Downloads the large data files into assets/ (not committed to git).
#   - JPL DE440s planetary ephemeris (Sun/Moon/Earth positions, 1849-2150)
#   - NASA Blue Marble Next Generation, one image per month (day surface)
#   - NASA Black Marble 2016 (city lights for the night side)
#   - NOAA ETOPO1 ground heights
#   - Natural Earth 1:10m country outlines and names (public domain)
# With --hires, also fetches the 21600x10800 Blue Marble for every month
# (~30 MB each, 2 km per pixel instead of 7.4 km); the app prefers these.
# Re-running skips files that are already present.
set -eu
cd "$(dirname "$0")/.."
mkdir -p assets

fetch() { # url dest
    if [ -s "$2" ]; then
        echo "have  $2"
        return
    fi
    echo "fetch $2"
    curl -fL --retry 3 -o "$2.part" "$1"
    mv "$2.part" "$2"
}

fetch https://ssd.jpl.nasa.gov/ftp/eph/planets/bsp/de440s.bsp assets/de440s.bsp

BMNG=https://assets.science.nasa.gov/content/dam/science/esd/eo/images/bmng/bmng-topography-bathymetry
i=1
for month in january february march april may june july august september october november december; do
    mm=$(printf '%02d' "$i")
    fetch "$BMNG/$month/world.topo.bathy.2004$mm.3x5400x2700.jpg" "assets/earth_day_$mm.jpg"
    i=$((i + 1))
done

fetch https://assets.science.nasa.gov/content/dam/science/esd/eo/images/imagerecords/144000/144898/BlackMarble_2016_01deg.jpg assets/earth_night.jpg

# Ground heights: NOAA ETOPO1 (1 arc-minute, ice surface, grid-registered
# int16). ~320 MB download, 467 MB unpacked.
if [ ! -s assets/etopo1_ice_g_i2.bin ]; then
    fetch https://www.ngdc.noaa.gov/mgg/global/relief/ETOPO1/data/ice_surface/grid_registered/binary/etopo1_ice_g_i2.zip \
        assets/etopo1_ice_g_i2.zip
    unzip -o -q assets/etopo1_ice_g_i2.zip etopo1_ice_g_i2.bin -d assets/unpack.part
    mv assets/unpack.part/etopo1_ice_g_i2.bin assets/
    rmdir assets/unpack.part
    rm assets/etopo1_ice_g_i2.zip
fi

# Country outlines (.shp) and names (.dbf), ~5 MB download.
COUNTRIES=ne_10m_admin_0_countries
if [ ! -s "assets/$COUNTRIES.shp" ] || [ ! -s "assets/$COUNTRIES.dbf" ]; then
    fetch "https://naciscdn.org/naturalearth/10m/cultural/$COUNTRIES.zip" "assets/$COUNTRIES.zip"
    unzip -o -q "assets/$COUNTRIES.zip" "$COUNTRIES.shp" "$COUNTRIES.dbf" -d assets/unpack.part
    mv "assets/unpack.part/$COUNTRIES.shp" "assets/unpack.part/$COUNTRIES.dbf" assets/
    rmdir assets/unpack.part
    rm "assets/$COUNTRIES.zip"
fi

if [ "${1:-}" = "--hires" ]; then
    i=1
    for month in january february march april may june july august september october november december; do
        mm=$(printf '%02d' "$i")
        fetch "$BMNG/$month/world.topo.bathy.2004$mm.3x21600x10800.jpg" "assets/earth_day_${mm}_hires.jpg"
        i=$((i + 1))
    done
fi
