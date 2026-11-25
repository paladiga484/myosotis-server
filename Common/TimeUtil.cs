using System.Globalization;

namespace Common;

public static class TimeUtil
{
    public static long UnixNow() => DateTimeOffset.UtcNow.ToUnixTimeSeconds();

    public static string ToIso(long unix) =>
        DateTimeOffset.FromUnixTimeSeconds(unix).UtcDateTime.ToString("yyyy-MM-dd'T'HH:mm:ss.fff'Z'", CultureInfo.InvariantCulture);

    public static string IsoNow() => ToIso(UnixNow());

    const string IsoFormat = "yyyy-MM-dd'T'HH:mm:ss.fff'Z'";

    /// <summary>
    /// A date as the game reads it. Its DateUtil takes dates only in exactly <see cref="ToIso"/>'s
    /// form (DateTime.ParseExact); anything else throws in the screen reading it, which then sits
    /// frozen. A date in another readable form (Mirror Dungeon runs saved before 1.119.2 have
    /// "yyyy-MM-dd HH:mm:ss", UTC) comes back in it; one that can't be read at all becomes now.
    /// </summary>
    public static string AsIso(string? date)
    {
        const DateTimeStyles utc = DateTimeStyles.AssumeUniversal | DateTimeStyles.AdjustToUniversal;
        if (string.IsNullOrEmpty(date))
            return IsoNow();
        if (DateTime.TryParseExact(date, IsoFormat, CultureInfo.InvariantCulture, utc, out _))
            return date;
        return DateTime.TryParse(date, CultureInfo.InvariantCulture, utc, out var d)
            ? d.ToString(IsoFormat, CultureInfo.InvariantCulture)
            : IsoNow();
    }
}
