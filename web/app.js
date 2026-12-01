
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

function readFields() {
    return [...fieldsContainer.querySelectorAll(".field-row")]
        .map(row => ({
            name: row.querySelector("input").value.trim(),
            type: row.querySelector("select").value
        }));
}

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

    let currentOffset = 0;

    result.fields.forEach(field => {
        if (field.padding_before > 0) {
            const paddingBlock = document.createElement("div");
            paddingBlock.className = "memory-block padding";

            paddingBlock.innerHTML =
                `<strong>Padding</strong>
                 <small>Offset ${currentOffset} · ${field.padding_before} bytes</small>`;

            map.appendChild(paddingBlock);
            currentOffset += field.padding_before;
        }

        const fieldBlock = document.createElement("div");
        fieldBlock.className = "memory-block";

        fieldBlock.innerHTML =
            `<strong>${field.name}</strong>
             <small>${field.type} · Offset ${field.offset} · ${field.size} bytes</small>`;

        map.appendChild(fieldBlock);
        currentOffset = field.offset + field.size;
    });

    if (result.tail_padding > 0) {
        const tailBlock = document.createElement("div");
        tailBlock.className = "memory-block padding";

        tailBlock.innerHTML =
            `<strong>Tail Padding</strong>
             <small>${result.tail_padding} bytes</small>`;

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
        console.error(error);
        alert("C++ engine error. Check the browser console.");
    }
}

document.getElementById("addFieldBtn")
    .addEventListener("click", () => addField());

document.getElementById("analyzeBtn")
    .addEventListener("click", analyze);

document.getElementById("resetBtn")
    .addEventListener("click", () => {
        fieldsContainer.replaceChildren();

        addField("count", "int32");
        addField("ratio", "float32");
        addField("enabled", "char");

        document.getElementById("structName").value = "Example";
        analyze();
    });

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

addField("count", "int32");
addField("ratio", "float32");
addField("enabled", "char");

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
