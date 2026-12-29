// Fitting belongs to a group, including one that holds a picture alone.
import { titled } from './field_rows';
export const fits = [
    { value: 'contain', label: 'Contain' },
    { value: 'cover', label: 'Cover' },
    { value: 'stretch', label: 'Stretch' },
];
export const align = [
    ...titled(['top-left', 'top', 'top-right', 'left']),
    { value: 'center', label: 'Centre' },
    ...titled(['right', 'bottom-left', 'bottom', 'bottom-right']),
];
