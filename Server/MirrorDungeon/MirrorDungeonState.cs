using Types.Server;

namespace Server.MirrorDungeon;

/// <summary>
/// Small shared mutations on a run's saved state, so the endpoints stay thin.
///
/// The server is a state-keeper: the client owns combat and sends results back. These helpers
/// exist to keep "what a node result means for the save" in one place rather than duplicated
/// across the node endpoints.
/// </summary>
public static class MirrorDungeonState
{
    /// <summary>Record the party chosen for the run.</summary>
    public static void ApplyFormation(
        MirrorDungeonSaveInfoFormat save, IReadOnlyList<MirrorDungeonFormationFormat> formation)
    {
        var info = save.currentInfo;

        // `dul` is the in-dungeon unit list and is positional - one entry per formation slot.
        info.dul = formation.Select(_ => new MirrorDungeonSaveUnitInfoFormat()).ToList();

        // `prevdul` keeps the identity behind each slot, which the client uses to restore a run.
        info.prevdul = formation
            .Select(f => new MirrorDungeonPrevUnitInfoFormat
            {
                pid = f.nextPersonalityId != 0 ? f.nextPersonalityId : f.pervPersonalityId,
            })
            .ToList();

        info.upids = info.prevdul.Select(u => u.pid).Where(pid => pid != 0).ToList();
    }

    /// <summary>
    /// A run that never got its party (no units chosen, no floor cleared). The client can't resume
    /// one - it builds the map's node UI from the party and throws, which leaves a black screen -
    /// so the server forgets it and the player simply enters again. A run with a party, or with
    /// any floor cleared, is kept as it is.
    /// </summary>
    public static bool NeverStarted(MirrorDungeonSaveInfoFormat save) =>
        (save.currentInfo?.dul?.Count ?? 0) == 0 && (save.currentInfo?.cfs?.Count ?? 0) == 0;

    /// <summary>Which floor a node id belongs to, using the encoding the generator applies.</summary>
    public static int FloorOf(MirrorDungeonSaveInfoFormat save, int nodeId) =>
        save.dungeonMap.ns.FirstOrDefault(n => n.nid == nodeId)?.f ?? 0;

    /// <summary>True when the node is that floor's terminal boss.</summary>
    public static bool IsBossNode(MirrorDungeonSaveInfoFormat save, int nodeId)
    {
        var node = save.dungeonMap.ns.FirstOrDefault(n => n.nid == nodeId);
        return node is not null && node.nnids.Count == 0;
    }

    /// <summary>
    /// Where the player stands: <c>cn</c> (the current node), <c>nr</c> (what became of it) and
    /// <c>pnids</c> (the nodes passed). The client draws the map from these as it opens it and
    /// throws on a missing current node (Player.log, MirrorDungeonNodeUIModelCreateSet, every MD
    /// entry since 1.119.0), so a run is never without one: a floor starts on its entry node, not
    /// yet entered.
    /// </summary>
    public static void StandOn(MirrorDungeonSaveInfoFormat save, DungeonMapNodeFormat node, DUNGEON_NODERESULT result)
    {
        save.currentInfo.cn = new DungeonMapNodeFormat { f = node.f, s = node.s, nid = node.nid };
        save.currentInfo.nr = (int)result;
    }

    /// <summary>The floor's entry node (its one step-0 node), or null when the floor has none.</summary>
    public static DungeonMapNodeFormat? EntryOf(MirrorDungeonSaveInfoFormat save, int floor) =>
        save.dungeonMap.ns.Where(n => n.f == floor && n.s == 0)
            .Select(n => new DungeonMapNodeFormat { f = n.f, s = n.s, nid = n.nid }).FirstOrDefault();

    /// <summary>A floor begins: the player on its entry node, nothing on it done yet.</summary>
    public static void StartFloor(MirrorDungeonSaveInfoFormat save, int floor)
    {
        if (EntryOf(save, floor) is { } entry)
            StandOn(save, entry, DUNGEON_NODERESULT.NONE);
    }

    /// <summary>A node left with this result: it stays the current node, and a won one is passed.</summary>
    public static void Leave(MirrorDungeonSaveInfoFormat save, DungeonMapNodeFormat node, DUNGEON_NODERESULT result)
    {
        StandOn(save, node, result);
        if (result == DUNGEON_NODERESULT.WIN && !save.currentInfo.pnids.Contains(node.nid))
            save.currentInfo.pnids.Add(node.nid);
    }

    /// <summary>Mark a floor cleared, once.</summary>
    public static void MarkFloorCleared(MirrorDungeonSaveInfoFormat save, int floor)
    {
        if (save.currentInfo.cfs.Any(c => c.floor == floor))
            return;

        save.currentInfo.cfs.Add(new MirrorDungeonClearedFloorFormat
        {
            floor = floor,
            difficulty = save.idx,
        });
    }
}
