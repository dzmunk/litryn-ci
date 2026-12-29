// A choice made from a kit field's list as the person makes it, for the component tests.
import type { KitChoice } from '../ui/kit/dropdown';

/** Opens the list of `field` and presses the choice whose value is `value`. */
export function choose(field: KitChoice, value: string) {
    field.click();
    const items = field.parentElement!.querySelectorAll<HTMLElement>('[role="menuitemcheckbox"]');
    items[field.choices.findIndex((c) => c.value === value)]!.click();
}
