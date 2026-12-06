(function () {
    var script = document.createElement("script");
    script.src = "https://cdn.jsdelivr.net/npm/mermaid@11/dist/mermaid.min.js";
    script.onload = function () {
        mermaid.initialize({ startOnLoad: false });

        document.querySelectorAll("pre code.language-mermaid").forEach(function (code) {
            var diagram = document.createElement("pre");
            diagram.className = "mermaid";
            diagram.textContent = code.textContent;
            code.parentElement.replaceWith(diagram);
        });

        mermaid.run();
    };
    document.head.appendChild(script);
})();
