// The gallery's notices, each with what can be done.
import * as kit from '../kit';
import { type Say, group } from './frame';

export function noticesGroup(say: Say) {
    // Notices, each with what can be done.
    return group(
        'Notices',
        kit.notice({
            tone: 'warning',
            text: 'Its Lua has not run: each call shows as a Needs trust block.',
            test: 'kit.notice-warning',
            actions: [
                kit.button({
                    label: 'Trust and run this document',
                    test: 'kit.notice-action',
                    onClick: () => say('notice: trust'),
                }),
            ],
        }),
        kit.notice({ tone: 'info', text: 'Opened read-only.', test: 'kit.notice-info' }),
        kit.notice({ tone: 'danger', text: 'The engine stopped.', test: 'kit.notice-danger' }),
    );
}
