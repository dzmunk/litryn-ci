// Tooltips: short text after a hover or focus delay; Escape hides it.
import './tooltip.css';
import { make, uid } from './dom';

const TOOLTIP_DELAY = 500;
let tip: HTMLElement | null = null;

function place(target: HTMLElement, shown: HTMLElement) {
    const r = target.getBoundingClientRect(),
        t = shown.getBoundingClientRect();
    const left = Math.min(
        Math.max(4, r.left + r.width / 2 - t.width / 2),
        innerWidth - t.width - 4,
    );
    const top = r.bottom + 6 + t.height > innerHeight ? r.top - t.height - 6 : r.bottom + 6;
    Object.assign(shown.style, { left: `${left}px`, top: `${top}px` });
}

/** A control's name with what its value is for, as its tooltip says them: "Size, for the selected
 * text". */
export const nameFor = (name: string, use: string) => (use ? `${name}, ${use}` : name);

export function tooltip(target: HTMLElement, text: string) {
    target.dataset.tooltip = text;
    target.removeAttribute('title');
    let timer = 0;
    const hide = () => {
        clearTimeout(timer);
        if (tip?.dataset.for === target.dataset.tooltipId) tip?.remove();
    };
    const show = () => {
        clearTimeout(timer);
        timer = window.setTimeout(() => {
            if (!target.isConnected || !target.dataset.tooltip) return;
            tip?.remove();
            tip = make('div', 'kit-tooltip', target.dataset.tooltip);
            tip.setAttribute('role', 'tooltip');
            target.dataset.tooltipId ??= uid('tip');
            tip.id = target.dataset.tooltipId;
            tip.dataset.for = tip.id;
            target.setAttribute('aria-describedby', tip.id);
            document.body.append(tip);
            place(target, tip);
        }, TOOLTIP_DELAY);
    };
    target.addEventListener('pointerenter', show);
    target.addEventListener('focus', show);
    target.addEventListener('pointerleave', hide);
    target.addEventListener('blur', hide);
    target.addEventListener('pointerdown', hide);
    target.addEventListener('keydown', (event) => {
        if (event.key === 'Escape') hide();
    });
}
