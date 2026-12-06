// android.location.LocationRequest -- parameters for a location-update
// request (interval, quality, etc.). Builder-shaped per AOSP. Mac.apk
// never delivers fixes, but the type + Builder must exist so apps that
// construct a request and pass it to LocationManager.requestLocationUpdates
// compile and run. Data holder only.
//
// Source: frameworks/base/location/java/android/location/LocationRequest.java
package android.location;

import android.os.Parcel;
import android.os.Parcelable;

import java.util.Objects;

public final class LocationRequest implements Parcelable {
    public static final int QUALITY_LOW_POWER = 104;
    public static final int QUALITY_BALANCED_POWER_ACCURACY = 102;
    public static final int QUALITY_HIGH_ACCURACY = 100;

    public static final long PASSIVE_INTERVAL = Long.MAX_VALUE;

    // The deprecated qualities a legacy (provider-named) request maps to (@SystemApi).
    /** @hide */ public static final int ACCURACY_FINE = QUALITY_HIGH_ACCURACY;
    /** @hide */ public static final int ACCURACY_BLOCK = QUALITY_BALANCED_POWER_ACCURACY;
    /** @hide */ public static final int ACCURACY_CITY = QUALITY_LOW_POWER;
    /** @hide */ public static final int POWER_NONE = 200;
    /** @hide */ public static final int POWER_LOW = 201;
    /** @hide */ public static final int POWER_HIGH = 203;

    /**
     * AOSP's sentinel for "the caller never set a minimum update interval", which
     * is NOT the same as setting it to 0 -- an unset minimum is derived from the
     * interval instead. Stored in the parcel verbatim.
     */
    private static final long IMPLICIT_MIN_UPDATE_INTERVAL = -1;
    private static final double LEGACY_IMPLICIT_MIN_UPDATE_INTERVAL_FACTOR = 1D / 6D;

    // Not final: the deprecated system setters below change a built request, as AOSP's do.
    private long intervalMillis;
    private long minUpdateIntervalMillis;
    private final float minUpdateDistanceMeters;
    private final int quality;
    private final long durationMillis;
    private final int maxUpdates;
    private final long maxUpdateDelayMillis;
    // @hide state a system caller (Google Play services' fused provider) sets; not parcelled, see below.
    private String provider;
    private boolean hideFromAppOps;
    private boolean locationSettingsIgnored;
    private boolean lowPower;
    private android.os.WorkSource workSource;

    private LocationRequest(Builder b) {
        this.intervalMillis = b.intervalMillis;
        this.minUpdateIntervalMillis = b.minUpdateIntervalMillis;
        this.minUpdateDistanceMeters = b.minUpdateDistanceMeters;
        this.quality = b.quality;
        this.durationMillis = b.durationMillis;
        this.maxUpdates = b.maxUpdates;
        this.maxUpdateDelayMillis = b.maxUpdateDelayMillis;
        this.hideFromAppOps = b.hideFromAppOps;
        this.locationSettingsIgnored = b.locationSettingsIgnored;
        this.lowPower = b.lowPower;
        this.workSource = b.workSource;
    }

    public long getIntervalMillis() { return intervalMillis; }

    /**
     * AOSP's bridge from the provider-named requestLocationUpdates(String, ...) to a
     * request (@hide, @UnsupportedAppUsage; Google Play services' fused provider calls it):
     * the provider picks the deprecated quality, a single shot is one update.
     * @hide
     */
    public static LocationRequest createFromDeprecatedProvider(String provider, long intervalMillis,
            float minUpdateDistanceMeters, boolean singleShot) {
        if (provider == null) throw new IllegalArgumentException("invalid provider: null");
        if (intervalMillis < 0) {
            intervalMillis = 0;
        } else if (intervalMillis == PASSIVE_INTERVAL) {
            intervalMillis = Long.MAX_VALUE - 1;
        }
        if (minUpdateDistanceMeters < 0) minUpdateDistanceMeters = 0;
        int quality;
        if (LocationManager.PASSIVE_PROVIDER.equals(provider)) {
            quality = POWER_NONE;
        } else if (LocationManager.GPS_PROVIDER.equals(provider)) {
            quality = ACCURACY_FINE;
        } else {
            quality = POWER_LOW;
        }
        Builder b = new Builder(intervalMillis);
        b.quality = quality;
        b.minUpdateDistanceMeters = minUpdateDistanceMeters;
        b.maxUpdates = singleShot ? 1 : Integer.MAX_VALUE;
        LocationRequest r = b.build();
        r.provider = provider;
        return r;
    }

    /** @hide The provider a deprecated request named, or null. */
    public String getProvider() { return provider; }

    /** @hide AOSP's deprecated setter: the minimum interval follows it down. */
    @Deprecated
    public LocationRequest setInterval(long millis) {
        if (millis < 0) throw new IllegalArgumentException("invalid interval: " + millis);
        intervalMillis = millis;
        if (minUpdateIntervalMillis > intervalMillis) minUpdateIntervalMillis = intervalMillis;
        return this;
    }

    /** @hide */ public void setHideFromAppOps(boolean hide) { hideFromAppOps = hide; }
    /** @hide */ public boolean isHiddenFromAppOps() { return hideFromAppOps; }
    /** @hide */ public LocationRequest setLocationSettingsIgnored(boolean ignored) {
        locationSettingsIgnored = ignored;
        return this;
    }
    /** @hide */ public boolean isLocationSettingsIgnored() { return locationSettingsIgnored; }
    /** @hide */ public boolean isLowPower() { return lowPower; }
    /** @hide */ public void setWorkSource(android.os.WorkSource source) { workSource = source; }
    /** @hide */ public android.os.WorkSource getWorkSource() { return workSource; }

    /**
     * AOSP does NOT return the interval when the minimum is unset -- it returns a
     * fraction of it (historically 1/6th), and otherwise min(minimum, interval).
     * Mirror that, because an app can read this back.
     */
    public long getMinUpdateIntervalMillis() {
        if (minUpdateIntervalMillis == IMPLICIT_MIN_UPDATE_INTERVAL) {
            return (long) (intervalMillis * LEGACY_IMPLICIT_MIN_UPDATE_INTERVAL_FACTOR);
        }
        // AOSP clamps because a deprecated setter can leave the two inconsistent.
        return Math.min(minUpdateIntervalMillis, intervalMillis);
    }

    public float getMinUpdateDistanceMeters() { return minUpdateDistanceMeters; }
    public int getQuality() { return quality; }
    public long getDurationMillis() { return durationMillis; }
    public int getMaxUpdates() { return maxUpdates; }
    public long getMaxUpdateDelayMillis() { return maxUpdateDelayMillis; }

    // === Parcelable =========================================================
    // AOSP's own parcel carries several @hide fields (provider, expireAt,
    // hideFromAppOps, adasGnssBypass, bypass, lowPower, WorkSource). Those are
    // system-server plumbing that no app can set or read, and Mac.apk has no
    // system server, so they are not modelled. The public fields are written in
    // AOSP's order so a reader of this parcel sees a coherent, self-consistent
    // request.
    public static final Creator<LocationRequest> CREATOR = new Creator<LocationRequest>() {
        @Override public LocationRequest createFromParcel(Parcel in) {
            Builder b = new Builder(in.readLong());
            b.quality = in.readInt();
            b.durationMillis = in.readLong();
            b.maxUpdates = in.readInt();
            b.minUpdateIntervalMillis = in.readLong();
            b.minUpdateDistanceMeters = in.readFloat();
            b.maxUpdateDelayMillis = in.readLong();
            return b.build();
        }
        @Override public LocationRequest[] newArray(int size) { return new LocationRequest[size]; }
    };

    @Override public int describeContents() { return 0; }

    @Override public void writeToParcel(Parcel parcel, int flags) {
        parcel.writeLong(intervalMillis);
        parcel.writeInt(quality);
        parcel.writeLong(durationMillis);
        parcel.writeInt(maxUpdates);
        parcel.writeLong(minUpdateIntervalMillis);
        parcel.writeFloat(minUpdateDistanceMeters);
        parcel.writeLong(maxUpdateDelayMillis);
    }

    @Override public boolean equals(Object o) {
        if (this == o) return true;
        if (o == null || getClass() != o.getClass()) return false;
        LocationRequest that = (LocationRequest) o;
        return intervalMillis == that.intervalMillis
                && quality == that.quality
                && durationMillis == that.durationMillis
                && maxUpdates == that.maxUpdates
                && minUpdateIntervalMillis == that.minUpdateIntervalMillis
                && Float.compare(that.minUpdateDistanceMeters, minUpdateDistanceMeters) == 0
                && maxUpdateDelayMillis == that.maxUpdateDelayMillis;
    }

    @Override public int hashCode() {
        return Objects.hash(intervalMillis, quality, minUpdateIntervalMillis,
                minUpdateDistanceMeters);
    }

    @Override public String toString() {
        StringBuilder s = new StringBuilder("Request[");
        if (intervalMillis == PASSIVE_INTERVAL) {
            s.append("PASSIVE");
        } else {
            s.append("@").append(intervalMillis).append("ms");
        }
        s.append(", quality=").append(quality);
        return s.append(']').toString();
    }

    public static final class Builder {
        private long intervalMillis;
        private long minUpdateIntervalMillis = IMPLICIT_MIN_UPDATE_INTERVAL;
        private float minUpdateDistanceMeters = 0f;
        private int quality = QUALITY_BALANCED_POWER_ACCURACY;
        private long durationMillis = Long.MAX_VALUE;
        private int maxUpdates = Integer.MAX_VALUE;
        private long maxUpdateDelayMillis = 0;
        private boolean hideFromAppOps;
        private boolean locationSettingsIgnored;
        private boolean lowPower;
        private android.os.WorkSource workSource;

        public Builder(long intervalMillis) { this.intervalMillis = intervalMillis; }

        public Builder(LocationRequest request) {
            this.intervalMillis = request.intervalMillis;
            this.minUpdateIntervalMillis = request.minUpdateIntervalMillis;
            this.minUpdateDistanceMeters = request.minUpdateDistanceMeters;
            this.quality = request.quality;
            this.durationMillis = request.durationMillis;
            this.maxUpdates = request.maxUpdates;
            this.maxUpdateDelayMillis = request.maxUpdateDelayMillis;
            this.hideFromAppOps = request.hideFromAppOps;
            this.locationSettingsIgnored = request.locationSettingsIgnored;
            this.lowPower = request.lowPower;
            this.workSource = request.workSource;
        }

        public Builder setIntervalMillis(long v) {
            // AOSP: Preconditions.checkArgumentInRange(v, 0, Long.MAX_VALUE, "intervalMillis").
            if (v < 0) throw new IllegalArgumentException("intervalMillis must be non-negative");
            this.intervalMillis = v;
            return this;
        }

        public Builder setMinUpdateIntervalMillis(long v) {
            if (v < 0) {
                throw new IllegalArgumentException("minUpdateIntervalMillis must be non-negative");
            }
            this.minUpdateIntervalMillis = v;
            return this;
        }

        /** Restores the "never explicitly set" state, per AOSP. */
        public Builder clearMinUpdateIntervalMillis() {
            this.minUpdateIntervalMillis = IMPLICIT_MIN_UPDATE_INTERVAL;
            return this;
        }

        public Builder setMinUpdateDistanceMeters(float v) {
            if (!(v >= 0)) {
                throw new IllegalArgumentException("minUpdateDistanceMeters must be non-negative");
            }
            this.minUpdateDistanceMeters = v;
            return this;
        }

        public Builder setQuality(int v) { this.quality = v; return this; }

        public Builder setDurationMillis(long v) {
            if (v < 1) throw new IllegalArgumentException("durationMillis must be at least 1");
            this.durationMillis = v;
            return this;
        }

        public Builder setMaxUpdates(int v) {
            if (v < 1) throw new IllegalArgumentException("maxUpdates must be at least 1");
            this.maxUpdates = v;
            return this;
        }

        public Builder setMaxUpdateDelayMillis(long v) {
            if (v < 0) {
                throw new IllegalArgumentException("maxUpdateDelayMillis must be non-negative");
            }
            this.maxUpdateDelayMillis = v;
            return this;
        }

        public Builder setWaitForAccurateLocation(boolean v) { return this; }

        // The @SystemApi builder setters (Play services' fused provider); kept on the request.
        public Builder setHiddenFromAppOps(boolean v) { this.hideFromAppOps = v; return this; }
        public Builder setLocationSettingsIgnored(boolean v) { this.locationSettingsIgnored = v; return this; }
        public Builder setLowPower(boolean v) { this.lowPower = v; return this; }
        public Builder setWorkSource(android.os.WorkSource v) { this.workSource = v; return this; }

        public LocationRequest build() { return new LocationRequest(this); }
    }
}
