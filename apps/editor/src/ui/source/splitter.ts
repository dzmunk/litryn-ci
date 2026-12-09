// The splitter between the source pane and the canvas: drag it, or press ← and →
// while it has focus, to give the source pane between a quarter and three quarters of the
// centre. Its width is the centre's `--split`, which the centre's grid reads.
import './splitter.css';
import { make } from '../kit/dom';

const NARROWEST = 25;
const WIDEST = 75;
const STEP = 2;

export function createSplitter() {
    const root = make('div', 'splitter');
    root.dataset.test = 'view.splitter';
    root.setAttribute('role', 'separator');
    root.tabIndex = 0;
    root.setAttribute('aria-label', 'Source pane width');
    root.setAttribute('aria-orientation', 'vertical');
    root.setAttribute('aria-valuemin', String(NARROWEST));
    root.setAttribute('aria-valuemax', String(WIDEST));
    root.setAttribute('aria-controls', 'source-pane');
    let split = 45;
    const setSplit = (value: number) => {
        split = Math.max(NARROWEST, Math.min(WIDEST, value));
        root.parentElement?.style.setProperty('--split', `${split}%`);
        root.setAttribute('aria-valuenow', String(Math.round(split)));
    };
    root.addEventListener('keydown', (event) => {
        if (event.key !== 'ArrowLeft' && event.key !== 'ArrowRight') return;
        event.preventDefault();
        setSplit(split + (event.key === 'ArrowLeft' ? -STEP : STEP));
    });
    root.addEventListener('pointerdown', (event) => {
        root.focus({ preventScroll: true });
        root.setPointerCapture(event.pointerId);
        event.preventDefault();
    });
    root.addEventListener('pointermove', (event) => {
        const centre = root.parentElement?.getBoundingClientRect();
        if (!centre || !root.hasPointerCapture(event.pointerId)) return;
        setSplit(((event.clientX - centre.left) / centre.width) * 100);
    });
    /** Gives the centre the splitter's width, once it is in place. */
    const show = () => setSplit(split);
    return { root, show };
}
