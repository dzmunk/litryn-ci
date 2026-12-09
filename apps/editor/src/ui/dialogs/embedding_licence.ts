// The export refusal's offer for a font whose licence forbids embedding (problem 3360, LANGUAGE
// "Fonts"): for each such file the document draws, "I have a licence that allows embedding…". A
// short confirmation states what the person asserts; then the file is licensed on this computer
// (state/embedding_licences) and the export runs again.
import { say, shown } from '../../messages/say';
import { browserStorage } from '../../state/preferences';
import { loadLicences } from '../../state/embedding_licences';

type Ports = {
    queryLibraries(): Promise<string>;
    licenseEmbedding(digests: readonly string[]): Promise<void>;
    confirm(question: string): boolean;
};
type Asset = { path: string; sha256: string; used: boolean; font?: { embedding: string } };

/** The restricted font files the document reads, as Dependencies lists them. */
async function restrictedFonts(ports: Pick<Ports, 'queryLibraries'>) {
    const { assets = [] } = JSON.parse(await ports.queryLibraries()) as { assets?: Asset[] };
    return assets.filter((asset) => asset.used && asset.font?.embedding === 'restricted');
}

/** Dependencies' Withdraw for a restricted file licensed on this computer: export refuses it again. */
export function withdrawLicence(
    ports: Pick<Ports, 'licenseEmbedding'>,
    asset: { path: string; sha256: string },
    refresh: () => Promise<void>,
    report: (m: string) => void,
) {
    const withdraw = document.createElement('button');
    withdraw.type = 'button';
    withdraw.dataset.test = 'dependencies.withdraw-licence';
    withdraw.textContent = 'Withdraw';
    withdraw.addEventListener('click', () => {
        report('');
        ports
            .licenseEmbedding(loadLicences(browserStorage()).filter((d) => d !== asset.sha256))
            .then(refresh)
            .then(() => report(say('dependencies.licence-withdrawn', { path: asset.path })))
            .catch((error) => report(shown(error)));
    });
    return withdraw;
}

/** One row per restricted file: its offer, which licenses it and exports again. */
export async function embeddingOffers(
    ports: Ports,
    again: () => void,
    report: (m: string) => void,
) {
    return (await restrictedFonts(ports)).map((asset) => {
        const row = document.createElement('li');
        row.dataset.licence = asset.path;
        const offer = document.createElement('button');
        offer.type = 'button';
        offer.dataset.test = 'export.embedding-licence';
        offer.textContent = `I have a licence that allows embedding ${asset.path}…`;
        offer.addEventListener('click', () => {
            const sha256 = asset.sha256.slice(0, 16);
            if (!ports.confirm(say('publishing.licence-assertion', { path: asset.path, sha256 })))
                return;
            void ports
                .licenseEmbedding([...loadLicences(browserStorage()), asset.sha256])
                .then(again, (error) => report(shown(error)));
        });
        row.append(offer);
        return row;
    });
}
