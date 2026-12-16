// A colour well's paint in force where none is written (`setInForce`), shown muted. Only lazily
// loaded parts set it (Properties' paint fields and an object in text's outline), so the shell's
// style.css does not carry its sheet: the first part that imports this adopts it.
import inForceCss from './colour_well.in_force.css?text';
import { adoptSheet } from './adopt_sheet';

adoptSheet(inForceCss);
