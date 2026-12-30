// @title Inline Links Demo
// @author eenk
-> foyer

=== foyer ===
You stand in the foyer of the Opera House. You can slip <a>north</a> into the bar, stop to <a>hang up your velvet cloak on the brass hook</a>, <a>**examine** the foyer</a>, or peer at the <a>locked cellar</a>.

+ [North] -> bar
* [Hang up your velvet cloak on the brass hook] -> cloakroom
+ [Examine the foyer]
    Dust motes drift beneath the chandelier.
    -> foyer

=== bar ===
The bar is pitch dark. You can <a>return to foyer</a>.

+ [Return to foyer] -> foyer

=== cloakroom ===
You hang the cloak neatly on the brass hook. You can head <a>south</a> back to the foyer.

+ [South] -> foyer
