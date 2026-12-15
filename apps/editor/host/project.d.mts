export const PROJECT_LIMIT: number;
export const PROJECT_ENTRY_LIMIT: number;
export const PROJECT_ENTRY_COUNT: number;
export function projectEntryAllowed(name: unknown): boolean;
export type Project = {
    manifest: {
        source: { size: number; sha256: string };
        profile: { size: number; sha256: string };
    };
    entries: Map<string, Uint8Array>;
    missing: string[];
    libraries: { path: string; sha256: string; bytes: Uint8Array | null }[];
    assets: { path: string; sha256: string; bytes: Uint8Array | null }[];
    catalogue: {
        path: string;
        family: string;
        version: string;
        sha256: string;
        bytes: Uint8Array | null;
    }[];
};
export function decodeProject(bytes: Uint8Array): Promise<Project>;
export function encodeProject(project: Project): Promise<Uint8Array>;
export function readProjectEntries(entries: Map<string, Uint8Array>): Promise<Project>;
export function requireProjectProfile(
    project: Project,
    expected: Uint8Array,
): { differs: string[] };
export function compareProjectProfile(
    stored: Uint8Array,
    expected: Uint8Array,
): { differs: string[] };
export function writeProjectEntries(input: {
    source: Uint8Array;
    profile: Uint8Array;
    fonts?: Uint8Array[];
    licenses?: Uint8Array[];
    libraries?: { path: string; bytes: Uint8Array }[];
    assets?: { path: string; bytes: Uint8Array }[];
    catalogue?: { path: string; family: string; version: string; bytes: Uint8Array }[];
}): Promise<Project>;
export function projectDigest(bytes: Uint8Array): Promise<string>;
export function base64Encode(bytes: Uint8Array): string;
export function base64Decode(text: string): Uint8Array<ArrayBuffer> | null;
