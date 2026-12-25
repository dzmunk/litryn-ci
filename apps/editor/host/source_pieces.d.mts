export class Pieces<T extends Uint8Array | string> {
    private constructor();
    static bytes(whole: Uint8Array): Pieces<Uint8Array>;
    static text(whole: string): Pieces<string>;
    readonly length: number;
    readonly count: number;
    whole(): T;
    slice(from: number, to: number): T;
    replace(from: number, to: number, middle: T): Pieces<T>;
}
