# tzdata

`tzdata` is the time zone database in Android's one-file form, what a device has at
`/apex/com.android.tzdata/etc/tz/tzdata`: made by `scripts/update_tzdata.sh` from IANA's release (public domain),
the version its first bytes name. `scripts/build_aosp_gfx.sh` puts it at `bin\aosp\tz\tzdata`. Its version is the
one of ICU's tables in that script (`TZ_VERSION`): change both together.
