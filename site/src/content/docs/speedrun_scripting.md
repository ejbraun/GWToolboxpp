---
title: "Speedrun Scripting Tools"
description: "How to select targets by name in SST, run triggered actions and recover from map loads or failed actions."
section: features
---

Enable **SpeedrunScriptingTools** under **SCTools** in Toolbox settings to configure scripts made from conditions, triggers and actions. A script can launch after its trigger fires and its conditions pass. Scripts normally wait for other running scripts unless their parallel-launch option allows otherwise. A globally exclusive script holds back new scripts until it finishes or leaves its critical section.

Dialogue triggers match decoded text without Guild Wars formatting tags. Item, agent, skill and quest names supplied by the scripting helpers also use plain decoded text.

## Change a hotkey

With **Hotkey** selected as the trigger, click the current binding or **Click to change key**. Hold any combination of Ctrl, Shift and Alt, then press the new key or a middle or side mouse button. If the key was already down when you opened the picker, release it and press it again. Press Esc or click outside to keep the old binding.

## Select a target by name

1. Target the NPC and open [Info](/docs/info/) → **Target → Advanced**.
2. Copy **Decoded Name** or **Decoded NPC Name**. Both use your current game text language.
3. In **Select target with characteristics**, choose **Name** and paste the text. For example, entering **Benton** matches **Benton** and **Captain Benton**.

Matching is case-sensitive. **Is** matches if either name contains the text. **Is not** requires both names to lack it. The action waits up to one second for pending names before choosing among resolved matches. You can close Info before running the script.

## Select a nearby hostile

In **Select target with characteristics**, add **Allegiance → Is → Hostile** and **Distance to player** with `<= 1250`. Both filters must match the same agent. In **Info → Target → Advanced**, a hostile shows allegiance `0x3`. The distance comparison includes exactly 1,250 units.

SST selects an available match immediately. If the first scan finds none, it checks again for up to 200 ms using fresh positions and allegiances. The distance limit stays the same. Hostile targeting works even when the party list is still loading.

Add **Status → Is → Alive** to exclude dead targets. **Require same model as target** limits the candidates to the selected living agent's model ID. Clear it to rotate through different enemy types. If your script has a player profession condition, check your own primary and secondary professions too.

**Rotate** moves to another eligible match when one exists. It favors unvisited agents and then uses **Prefer non-hexed** and the chosen sorting rule to break ties. Both ordinary and degeneration hexes count. Rotation history resets when you change instances.

Hotkey and packet triggers keep ordinary script conditions that matched at the event. Instance-load conditions wait until the map is ready. The skillbar slot condition accepts slots 1 through 8.

## Use Skill actions

**Use skill** supports a SkillID or a skillbar slot. Both forms wait for Guild Wars to confirm that the matching character activated the requested skill. Instant skills also require their activation notification. Confirmation advances the script on the next update without an added ping delay; simply submitting a request or seeing the casting animation stop is not enough.

While confirmation is pending, SST checks the player and timeout once per measured ping, using the higher of the client's current and average ping. The interval is bounded between 50 ms and 5 seconds, with a 250 ms fallback when ping is unavailable. The timeout starts when the request is dispatched and allows twice the skill's normal activation-plus-aftercast time (up to 30 seconds), plus four ping intervals or one second, whichever is longer. A rising ping extends that allowance; a later decrease does not shorten it. These checks do not block the game thread.

An interrupted cast, rejected request, or missing confirmation gives the skill action one additional attempt. If that attempt also fails, SST stops the affected script with a log message and releases its queued actions. It does not advance to dependent actions as if the cast succeeded. Loading another script or changing maps cancels pending requests; missing skillbars and invalid slots fail safely. Explicit Wait and Wait Until actions remain available for other game states.

Toolbox refreshes the game input frame and releases simulated keys on the following game loop.

## Movement actions

For **Move to** and **Move to distance from current target**, the former **Immediately finish** option is now **Finish when movement starts**. Existing script exports use the updated behavior automatically. SST sends the move immediately and advances when the character starts moving or is already within the destination's accuracy range; it does not wait for the full journey.

If the character stays idle, SST retries the move at intervals based on the client's ping. Movement is checked every update, so success does not add a full ping of delay. The request times out after four ping intervals or one second, whichever is longer, measured from its first dispatch. Rising ping extends the allowance; falling ping only changes the retry interval. The same ping bounds and fallback described for skills apply.

A rejected request or timeout gives the movement-start action one additional attempt, using the same ping-based checks and timeout. If the second attempt fails, SST stops the affected script with a log message. Clearing or replacing the script cancels its pending movement-start requests and retries. The other movement modes keep their existing arrival and retry behavior.

## Loading screens and action failures

Actions pause during loading screens. Map changes clear the old running actions and trigger state; instance-load scripts resume after the new map and player are ready. Fork revision 3 fixes a loading-state race that could leave scripting paused until another map change.

Some actions wait for game events. If an expected event never arrives, a script can otherwise keep later scripts waiting indefinitely. SST retries these checked actions once before stopping the affected script and identifying the failed action in the script log. Each attempt keeps the existing timeout:

- **Repop minipet** allows up to 30 seconds for the item cooldown and the expected spawn event.
- **Talk with NPC** allows up to 60 seconds for movement or a dialog, and stops when the target becomes invalid.
- **Keyboard movement** stops waiting after 5 seconds if movement never starts, or immediately if the movement function is unavailable.

The retry belongs to the individual action in that script run. In conditional and random blocks, only the failed action restarts; earlier actions and branch selection are preserved. Failed-attempt cleanup removes its event listeners and cancels pending requests before retrying. A new script run gets a fresh retry allowance. Actions without completion checks do not gain automatic retries.

**Stop Script** intentionally ends the current run, including when used inside conditional or random actions. It skips the remaining actions without reporting an error, releases active action state, and leaves the script available for its next trigger.

Explicit **Wait** and **Wait Until** actions retain their configured behavior. A Wait Until condition that never becomes true can still intentionally hold a script. Check these conditions and critical sections when diagnosing a script that remains active.

Else-if branches now contribute to a conditional action's waiting behavior, so a blocking action in an else-if branch is allowed to complete. Loading a replacement script configuration clears the old active action state.

If a problem persists, include the Toolbox version and test build label, the affected script or export, its trigger, the last reported action, and whether the issue began after changing maps. A report that scripts stop after roughly an hour does not by itself establish a time-based limit.
