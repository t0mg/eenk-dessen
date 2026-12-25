-> act_one

=== act_one ===
# CHAPTER: Act I - The Gate
You stand before the rusted iron gate of the citadel.
Cold wind howls through the bars as you inspect the heavy lock.
+ [Enter Act II] -> act_two
+ [Wait at the gate] -> wait_gate

=== wait_gate ===
You wait a moment, listening to the storm.
-> act_one

=== act_two ===
# CHAPTER: Act II - The Vault
Inside the silent vault, two doors beckon from the shadows.
A golden pedestal glints beneath the northern arch.
+ [Take the deadly trap] -> death_end
+ [Take the safe exit] -> victory_end

=== death_end ===
The floor collapses beneath your boots. Everything fades to black.
-> END

=== victory_end ===
You step into the morning sun, victorious and free.
-> END
