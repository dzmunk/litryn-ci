// The commands the document and its libraries declare, from the native query that reads them
// without executing anything. Source's completion list (edits/completion.ts) and the close names a
// problem's fix offers (edits/close_names.ts) search it; both load with the parts that show them,
// the shell reads this alone.

// One input of a \command: its type name, and a default unless it is required.
export type SchemaField = {
    name: string;
    type: string;
    required: boolean;
    default?: string;
    choices?: string[];
};

export type SchemaCommand = {
    name: string;
    subject?: string;
    takes: 'none' | 'inline' | 'blocks';
    returns: string; // inline, blocks, or value for a native value function
    inputs: SchemaField[];
};

export type CommandSchema = {
    commands: SchemaCommand[];
    problem?: { from: number; to: number; message: string };
};

export const emptySchema: CommandSchema = { commands: [] };

export function parseCommandSchema(text: string): CommandSchema {
    const value = JSON.parse(text) as CommandSchema;
    if (!value || !Array.isArray(value.commands)) throw Error('Malformed command schema');
    return value;
}

/** A command the document or a library it uses declares, `qualifier.name` for a library's, and
 * the names of its inputs. */
export interface DeclaredCommand {
    name: string;
    options: readonly string[];
}

/** The declared commands a command schema lists, with their inputs. */
export function declaredIn({ commands }: CommandSchema): DeclaredCommand[] {
    return commands.map((c) => ({ name: c.name, options: c.inputs.map((f) => f.name) }));
}
