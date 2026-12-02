#!/usr/bin/env node
// Validates a `krvm surface 1` --dump-schema document against the frozen
// docs/vm-cli.schema.json (ADR 0074).
//
// The repository has no JSON-Schema dependency, so this script implements the
// subset the frozen file uses: $ref into $defs, type (including type arrays),
// const, enum, oneOf, required, properties, additionalProperties, items,
// minItems/maxItems, uniqueItems, minProperties/propertyNames, minLength,
// minimum/maximum and pattern. A keyword the file does not use is rejected rather
// than ignored, so extending the schema here fails loudly instead of passing
// silently.
//
// Usage: node tools/check-vmcli-schema.mjs <schema.json> <document.json>
// Exit:  0 valid, 1 invalid, 2 usage or I/O fault.

import { readFileSync } from 'node:fs';

const KNOWN_KEYWORDS = new Set([
  '$schema', '$id', 'title', 'description', '$defs', '$ref', 'type', 'const',
  'enum', 'oneOf', 'required', 'properties', 'additionalProperties', 'items',
  'minItems', 'maxItems', 'uniqueItems', 'minProperties', 'propertyNames',
  'minLength', 'minimum', 'maximum', 'pattern',
]);

const [schemaPath, documentPath, ...rest] = process.argv.slice(2);
if (!schemaPath || !documentPath || rest.length !== 0) {
  console.error('usage: node tools/check-vmcli-schema.mjs <schema.json> <document.json>');
  process.exit(2);
}

function deepEqual(left, right) {
  if (left === right) return true;
  if (Array.isArray(left) && Array.isArray(right)) {
    return left.length === right.length && left.every((value, index) => deepEqual(value, right[index]));
  }
  if (left !== null && right !== null && typeof left === 'object' && typeof right === 'object') {
    const leftKeys = Object.keys(left);
    const rightKeys = Object.keys(right);
    return leftKeys.length === rightKeys.length &&
      leftKeys.every((key) => Object.prototype.hasOwnProperty.call(right, key) && deepEqual(left[key], right[key]));
  }
  return false;
}

function valueType(value) {
  if (value === null) return 'null';
  if (Array.isArray(value)) return 'array';
  if (Number.isInteger(value)) return 'integer';
  return typeof value;
}

function matchesType(value, type) {
  switch (type) {
    case 'integer': return Number.isInteger(value);
    case 'number': return typeof value === 'number';
    case 'array': return Array.isArray(value);
    case 'object': return value !== null && typeof value === 'object' && !Array.isArray(value);
    case 'null': return value === null;
    default: return typeof value === type;
  }
}

function resolveRef(root, ref) {
  if (!ref.startsWith('#/')) throw new Error(`unsupported $ref '${ref}'`);
  let node = root;
  for (const part of ref.slice(2).split('/')) {
    const key = part.replace(/~1/g, '/').replace(/~0/g, '~');
    if (node === null || typeof node !== 'object' || !(key in node)) {
      throw new Error(`$ref '${ref}' does not resolve`);
    }
    node = node[key];
  }
  return node;
}

function assertKnownKeywords(schema) {
  for (const key of Object.keys(schema)) {
    if (!KNOWN_KEYWORDS.has(key)) {
      throw new Error(`the validator does not implement schema keyword '${key}'`);
    }
  }
}

// Returns a list of one-line failures; empty means the value satisfies the schema.
function validate(schema, value, path, root) {
  if (schema === true) return [];
  if (schema === null || typeof schema !== 'object') {
    throw new Error(`schema at ${path} is not an object`);
  }
  assertKnownKeywords(schema);
  const errors = [];

  if (schema.$ref !== undefined) {
    return validate(resolveRef(root, schema.$ref), value, path, root);
  }

  if (schema.type !== undefined) {
    const types = Array.isArray(schema.type) ? schema.type : [schema.type];
    if (!types.some((type) => matchesType(value, type))) {
      return [`${path}: expected ${types.join(' or ')}, got ${valueType(value)}`];
    }
  }

  if (schema.const !== undefined && !deepEqual(schema.const, value)) {
    errors.push(`${path}: expected ${JSON.stringify(schema.const)}, got ${JSON.stringify(value)}`);
  }

  if (schema.enum !== undefined && !schema.enum.some((allowed) => deepEqual(allowed, value))) {
    errors.push(`${path}: ${JSON.stringify(value)} is not one of ${schema.enum.map((v) => JSON.stringify(v)).join(', ')}`);
  }

  if (schema.oneOf !== undefined) {
    const matching = schema.oneOf.filter((branch) => validate(branch, value, path, root).length === 0);
    if (matching.length !== 1) {
      errors.push(`${path}: matches ${matching.length} of ${schema.oneOf.length} oneOf branches, expected exactly 1`);
    }
  }

  if (value !== null && typeof value === 'object' && !Array.isArray(value)) {
    const properties = schema.properties ?? {};
    if (schema.required !== undefined) {
      for (const key of schema.required) {
        if (!(key in value)) errors.push(`${path}: missing required key '${key}'`);
      }
    }
    if (schema.minProperties !== undefined && Object.keys(value).length < schema.minProperties) {
      errors.push(`${path}: has ${Object.keys(value).length} keys, at least ${schema.minProperties} required`);
    }
    for (const [key, child] of Object.entries(value)) {
      const childPath = `${path}.${key}`;
      if (Object.prototype.hasOwnProperty.call(properties, key)) {
        errors.push(...validate(properties[key], child, childPath, root));
      } else if (schema.additionalProperties === false) {
        errors.push(`${childPath}: unexpected key`);
      } else if (schema.additionalProperties !== undefined && typeof schema.additionalProperties === 'object') {
        errors.push(...validate(schema.additionalProperties, child, childPath, root));
      }
      if (schema.propertyNames !== undefined) {
        errors.push(...validate(schema.propertyNames, key, childPath, root));
      }
    }
  }

  if (Array.isArray(value)) {
    if (schema.minItems !== undefined && value.length < schema.minItems) {
      errors.push(`${path}: has ${value.length} items, at least ${schema.minItems} required`);
    }
    if (schema.maxItems !== undefined && value.length > schema.maxItems) {
      errors.push(`${path}: has ${value.length} items, at most ${schema.maxItems} allowed`);
    }
    if (schema.uniqueItems === true) {
      for (let left = 0; left < value.length; ++left) {
        for (let right = left + 1; right < value.length; ++right) {
          if (deepEqual(value[left], value[right])) {
            errors.push(`${path}[${right}]: duplicate of ${path}[${left}]`);
          }
        }
      }
    }
    if (schema.items !== undefined) {
      value.forEach((item, index) => {
        errors.push(...validate(schema.items, item, `${path}[${index}]`, root));
      });
    }
  }

  if (typeof value === 'string') {
    if (schema.minLength !== undefined && value.length < schema.minLength) {
      errors.push(`${path}: is ${value.length} characters, at least ${schema.minLength} required`);
    }
    if (schema.pattern !== undefined && !new RegExp(schema.pattern, 'u').test(value)) {
      errors.push(`${path}: ${JSON.stringify(value)} does not match ${schema.pattern}`);
    }
  }

  if (typeof value === 'number') {
    if (schema.minimum !== undefined && value < schema.minimum) {
      errors.push(`${path}: ${value} is below the minimum ${schema.minimum}`);
    }
    if (schema.maximum !== undefined && value > schema.maximum) {
      errors.push(`${path}: ${value} is above the maximum ${schema.maximum}`);
    }
  }

  return errors;
}

function readJson(path, label) {
  try {
    return JSON.parse(readFileSync(path, 'utf8'));
  } catch (error) {
    console.error(`vmcli schema: cannot read ${label} '${path}': ${error.message}`);
    process.exit(2);
  }
}

const schema = readJson(schemaPath, 'schema');
const document = readJson(documentPath, 'document');
let failures;
try {
  failures = validate(schema, document, '$', schema);
} catch (error) {
  console.error(`vmcli schema: ${error.message}`);
  process.exit(2);
}
if (failures.length !== 0) {
  for (const failure of failures) console.error(failure);
  console.error(`vmcli schema: ${documentPath} does not satisfy ${schemaPath} (${failures.length} failure(s))`);
  process.exit(1);
}
console.log(`vmcli schema: ${documentPath} satisfies ${schemaPath}`);
