
let wasmModule = null;

const fieldsContainer = document.getElementById("fields");

const typeOptions = [
    "char",
    "int32",
    "uint32",
    "float32",
    "int64",
    "float64"
];

// ============================================================
// FIELD EDITOR
// ============================================================

function addField(name = "", type = "int32") {
    const row = document.createElement("div");
    row.className = "field-row";

    const nameInput = document.createElement("input");
    nameInput.placeholder = "Field name";
    nameInput.value = name;

    const typeSelect = document.createElement("select");

    typeOptions.forEach(typeName => {
        const option = document.createElement("option");

        option.value = typeName;
        option.textContent = typeName;

        if (typeName === type) {
            option.selected = true;
        }

        typeSelect.appendChild(option);
    });

    const removeButton = document.createElement("button");

    removeButton.textContent = "×";
    removeButton.className = "remove-field";
    removeButton.type = "button";

    removeButton.addEventListener("click", () => {
        row.remove();

        if (fieldsContainer.children.length === 0) {
            addField();
        }
    });

    row.append(nameInput, typeSelect, removeButton);
    fieldsContainer.appendChild(row);
}

// ============================================================
// READ FIELDS
// ============================================================

function readFields() {
    return [...fieldsContainer.querySelectorAll(".field-row")]
        .map(row => ({
            name: row.querySelector("input").value.trim(),
            type: row.querySelector("select").value
        }));
}

// ============================================================
// MEMORY LAYOUT DISPLAY
// ============================================================

function renderLayout(result) {
    const dataSize = result.fields.reduce(
        (total, field) => total + field.size,
        0
    );

    document.getElementById("sizeMetric").textContent =
        result.total_size + " bytes";

    document.getElementById("dataMetric").textContent =
        dataSize + " bytes";

    document.getElementById("paddingMetric").textContent =
        (result.total_size - dataSize) + " bytes";

    document.getElementById("alignMetric").textContent =
        result.structure_alignment + " bytes";

    const map = document.getElementById("memoryMap");
    map.replaceChildren();

    result.fields.forEach(field => {
        if (field.padding_before > 0) {
            const paddingBlock = document.createElement("div");
            paddingBlock.className = "memory-block padding";

            const title = document.createElement("strong");
            title.textContent = "Padding";

            const details = document.createElement("small");
            details.textContent =
                `Offset ${field.offset - field.padding_before} · ` +
                `${field.padding_before} bytes`;

            paddingBlock.append(title, details);
            map.appendChild(paddingBlock);
        }

        const fieldBlock = document.createElement("div");
        fieldBlock.className = "memory-block";

        const title = document.createElement("strong");
        title.textContent = field.name;

        const details = document.createElement("small");
        details.textContent =
            `${field.type} · Offset ${field.offset} · ` +
            `${field.size} bytes`;

        fieldBlock.append(title, details);
        map.appendChild(fieldBlock);
    });

    if (result.tail_padding > 0) {
        const tailBlock = document.createElement("div");
        tailBlock.className = "memory-block padding";

        const title = document.createElement("strong");
        title.textContent = "Tail Padding";

        const details = document.createElement("small");
        details.textContent = `${result.tail_padding} bytes`;

        tailBlock.append(title, details);
        map.appendChild(tailBlock);
    }

    const tableBody = document.getElementById("detailsBody");
    tableBody.replaceChildren();

    result.fields.forEach(field => {
        const row = document.createElement("tr");

        [
            field.name,
            field.type,
            field.offset,
            field.size,
            field.padding_before
        ].forEach(value => {
            const cell = document.createElement("td");
            cell.textContent = value;
            row.appendChild(cell);
        });

        tableBody.appendChild(row);
    });
}

// ============================================================
// MEMORY ANALYSIS
// ============================================================

function analyze() {
    if (!wasmModule) {
        alert("C++ WebAssembly engine is still loading.");
        return;
    }

    const fields = readFields();

    if (fields.length === 0 || fields.some(field => !field.name)) {
        alert("Enter a name for every field.");
        return;
    }

    const names = fields.map(field => field.name);

    if (new Set(names).size !== names.length) {
        alert("Field names must be unique.");
        return;
    }

    try {
        const result = wasmModule.analyzeLayout(fields);

        renderLayout(result);

        const comparison = wasmModule.compareLayout(fields);

        document.getElementById("originalSize").textContent =
            comparison.original.total_size + " bytes";

        document.getElementById("optimizedSize").textContent =
            comparison.optimized.total_size + " bytes";

        document.getElementById("savedBytes").textContent =
            comparison.bytes_saved + " bytes";

        document.getElementById("savedPercent").textContent =
            comparison.percentage_saved.toFixed(2) + "%";

        document.getElementById("optimizationNote").textContent =
            "Results calculated by the C++ engine.";

    } catch (error) {
        console.error("Memory analysis failed:", error);
        alert("C++ engine error. Check the browser console.");
    }
}

// ============================================================
// C / C++ STRUCT PARSER
// ============================================================

function parseCppStruct() {
    const input = document.getElementById("structInput");
    const message = document.getElementById("parserMessage");

    function showMessage(text, isError = false) {
        message.textContent = text;
        message.style.color = isError ? "#f87171" : "#93c5fd";
    }

    const source = input.value.trim();

    if (!source) {
        showMessage("Paste a C/C++ struct declaration first.", true);
        return;
    }

    // Remove single-line and multi-line comments.
    const cleanedSource = source
        .replace(/\/\/.*$/gm, "")
        .replace(/\/\*[\s\S]*?\*\//g, "");

    // Find the structure declaration.
    const structMatch = cleanedSource.match(
        /\bstruct\s+([A-Za-z_]\w*)\s*\{([\s\S]*?)\}\s*;?/
    );

    if (!structMatch) {
        showMessage(
            "Invalid structure. Use: struct Name { fields; };",
            true
        );
        return;
    }

    const structName = structMatch[1];
    const structBody = structMatch[2];

    // C/C++ types mapped to Memora's supported engine types.
    const typeMap = {
        "char": "char",
        "signed char": "char",

        "int": "int32",
        "int32_t": "int32",

        "unsigned int": "uint32",
        "uint32_t": "uint32",

        "float": "float32",
        "double": "float64",

        "long long": "int64",
        "long long int": "int64",
        "long long unsigned": "uint32",
        "long long unsigned int": "uint32",
        "int64_t": "int64"
    };

    const parsedFields = [];

    const declarations = structBody
        .split(";")
        .map(declaration => declaration.trim())
        .filter(Boolean);

    for (const declaration of declarations) {
        const fieldMatch = declaration.match(
            /^(?:(?:const|volatile)\s+)*(unsigned\s+int|signed\s+char|long\s+long\s+unsigned\s+int|long\s+long\s+unsigned|long\s+long\s+int|long\s+long|int32_t|uint32_t|int64_t|char|int|float|double)\s+([A-Za-z_]\w*)$/
        );

        if (!fieldMatch) {
            showMessage(
                "Unsupported field declaration: " + declaration,
                true
            );
            return;
        }

        const cppType = fieldMatch[1];
        const fieldName = fieldMatch[2];

        if (!typeMap[cppType]) {
            showMessage(
                "Unsupported C/C++ type: " + cppType,
                true
            );
            return;
        }

        parsedFields.push({
            name: fieldName,
            type: typeMap[cppType]
        });
    }

    if (parsedFields.length === 0) {
        showMessage("No supported fields found.", true);
        return;
    }

    const fieldNames = parsedFields.map(field => field.name);

    if (new Set(fieldNames).size !== fieldNames.length) {
        showMessage("Duplicate field names are not allowed.", true);
        return;
    }

    // Load parsed fields into the existing field editor.
    fieldsContainer.replaceChildren();

    parsedFields.forEach(field => {
        addField(field.name, field.type);
    });

    // Update structure name.
    document.getElementById("structName").value = structName;

    // Run the actual C++ WebAssembly analyzer.
    analyze();

    showMessage(
        `Successfully parsed ${structName}: ` +
        `${parsedFields.length} fields loaded.`
    );
}

// ============================================================
// BUTTON EVENTS
// ============================================================

document.getElementById("addFieldBtn")
    .addEventListener("click", () => addField());

document.getElementById("analyzeBtn")
    .addEventListener("click", analyze);

document.getElementById("parseStructBtn")
    .addEventListener("click", parseCppStruct);

document.getElementById("resetBtn")
    .addEventListener("click", () => {
        fieldsContainer.replaceChildren();

        addField("count", "int32");
        addField("ratio", "float32");
        addField("enabled", "char");

        document.getElementById("structName").value = "Example";

        document.getElementById("structInput").value = "";
        document.getElementById("parserMessage").textContent = "";

        analyze();
    });

// ============================================================
// ANALYZE / OPTIMIZE MODE
// ============================================================

document.querySelectorAll(".mode-tab").forEach(button => {
    button.addEventListener("click", () => {
        document.querySelectorAll(".mode-tab").forEach(tab => {
            tab.classList.toggle("active", tab === button);
        });

        const optimizationMode = button.dataset.mode === "optimize";

        document.getElementById("optimizationPanel")
            .classList.toggle("hidden", !optimizationMode);

        if (optimizationMode) {
            analyze();
        }
    });
});

// ============================================================
// INITIAL FIELDS
// ============================================================

addField("count", "int32");
addField("ratio", "float32");
addField("enabled", "char");

// ============================================================
// LOAD C++ WEBASSEMBLY ENGINE
// ============================================================

createMemoraModule()
    .then(module => {
        wasmModule = module;

        console.log(
            "Memora C++ WebAssembly engine loaded:",
            wasmModule.getEngineVersion()
        );

        analyze();
    })
    .catch(error => {
        console.error("WebAssembly loading failed:", error);
        alert("Could not load Memora C++ engine.");
    });
