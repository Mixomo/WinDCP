// Fields that take a standard code: the text stays free, and an arrow beside it lists the usual values. Included by ui.cpp
// inside its namespace.

struct CodeName {
    const char* code;
    const char* es;
    const char* en;
};

// Language tags, RFC 5646 (built on ISO 639 and ISO 3166).
const CodeName kLanguages[] = {
    {"es", "Español", "Spanish"}, {"es-ES", "Español (España)", "Spanish (Spain)"}, {"es-419", "Español (Latinoamérica)", "Spanish (Latin America)"},
    {"es-AR", "Español (Argentina)", "Spanish (Argentina)"}, {"es-MX", "Español (México)", "Spanish (Mexico)"}, {"en", "Inglés", "English"},
    {"en-US", "Inglés (EE. UU.)", "English (US)"}, {"en-GB", "Inglés (Reino Unido)", "English (UK)"}, {"fr", "Francés", "French"}, {"fr-CA", "Francés (Canadá)", "French (Canada)"},
    {"de", "Alemán", "German"}, {"it", "Italiano", "Italian"}, {"pt", "Portugués", "Portuguese"}, {"pt-BR", "Portugués (Brasil)", "Portuguese (Brazil)"},
    {"ca", "Catalán", "Catalan"}, {"eu", "Euskera", "Basque"}, {"gl", "Gallego", "Galician"}, {"qu", "Quechua", "Quechua"}, {"gn", "Guaraní", "Guarani"},
    {"nl", "Neerlandés", "Dutch"}, {"sv", "Sueco", "Swedish"}, {"no", "Noruego", "Norwegian"}, {"da", "Danés", "Danish"}, {"fi", "Finés", "Finnish"},
    {"pl", "Polaco", "Polish"}, {"cs", "Checo", "Czech"}, {"ru", "Ruso", "Russian"}, {"uk", "Ucraniano", "Ukrainian"}, {"el", "Griego", "Greek"},
    {"tr", "Turco", "Turkish"}, {"ar", "Árabe", "Arabic"}, {"he", "Hebreo", "Hebrew"}, {"hi", "Hindi", "Hindi"}, {"ja", "Japonés", "Japanese"},
    {"ko", "Coreano", "Korean"}, {"zh-Hans", "Chino simplificado", "Chinese, simplified"}, {"zh-Hant", "Chino tradicional", "Chinese, traditional"},
    {"yue", "Cantonés", "Cantonese"}, {"zxx", "Sin contenido lingüístico", "No linguistic content"}, {"mul", "Varios idiomas", "Several languages"}, {"und", "Sin determinar", "Undetermined"},
};
// Sign languages, ISO 639-3.
const CodeName kSignLanguages[] = {
    {"ssp", "Lengua de signos española", "Spanish Sign Language"}, {"aed", "Lengua de señas argentina", "Argentine Sign Language"},
    {"mfs", "Lengua de señas mexicana", "Mexican Sign Language"}, {"csn", "Lengua de señas colombiana", "Colombian Sign Language"},
    {"csg", "Lengua de señas chilena", "Chilean Sign Language"}, {"prl", "Lengua de señas peruana", "Peruvian Sign Language"},
    {"ugy", "Lengua de señas uruguaya", "Uruguayan Sign Language"}, {"bzs", "Lengua de señas brasileña (Libras)", "Brazilian Sign Language"},
    {"ase", "Estadounidense (ASL)", "American Sign Language"}, {"bfi", "Británica (BSL)", "British Sign Language"}, {"fsl", "Francesa", "French Sign Language"},
    {"gsg", "Alemana", "German Sign Language"}, {"ise", "Italiana", "Italian Sign Language"}, {"psr", "Portuguesa", "Portuguese Sign Language"},
};
// Release territories: ISO 3166-1 alpha-2 countries and UN M.49 regions.
const CodeName kTerritories[] = {
    {"ES", "España", "Spain"}, {"AR", "Argentina", "Argentina"}, {"MX", "México", "Mexico"}, {"CO", "Colombia", "Colombia"}, {"CL", "Chile", "Chile"},
    {"PE", "Perú", "Peru"}, {"UY", "Uruguay", "Uruguay"}, {"US", "Estados Unidos", "United States"}, {"CA", "Canadá", "Canada"}, {"BR", "Brasil", "Brazil"},
    {"GB", "Reino Unido", "United Kingdom"}, {"FR", "Francia", "France"}, {"DE", "Alemania", "Germany"}, {"IT", "Italia", "Italy"}, {"PT", "Portugal", "Portugal"},
    {"419", "Latinoamérica y el Caribe", "Latin America and the Caribbean"}, {"001", "Mundo", "World"},
};
#include "ui_ratings.inc"
const CodeName kMpaaLabels[] = {
    {"G", "Todos los públicos", "General audiences"}, {"PG", "Se sugiere orientación paterna", "Parental guidance suggested"},
    {"PG-13", "Menores de 13 con precaución", "Parents strongly cautioned"}, {"R", "Restringida", "Restricted"}, {"NC-17", "Prohibida a 17 o menos", "No one 17 and under"},
};

// An arrow that lists `list`; choosing one writes its code into `buf`.
void CodeListOf(const char* id, char* buf, size_t size, const CodeName* list, size_t count) {
    const float s = fl::Scale();
    ImGui::SetNextWindowSizeConstraints(ImVec2(320 * s, 0), ImVec2(520 * s, 360 * s));
    bool open = false;
    {
        const fl::FloatLook look(10, 10);
        open = ImGui::BeginCombo(id, "", ImGuiComboFlags_NoPreview | ImGuiComboFlags_HeightLarge);
    }
    if (open) {
        for (const CodeName& c : std::vector<CodeName>(list, list + count))
            if (ImGui::Selectable(std::strncmp(c.code, "http", 4) == 0 ? tr(c.es, c.en) : (std::string(c.code) + "   " + tr(c.es, c.en)).c_str(), std::strcmp(buf, c.code) == 0)) CopyTo(buf, size, c.code);   // an address would push the name out of sight
        ImGui::EndCombo();
    }
}

template <size_t N> void CodeList(const char* id, char* buf, size_t size, const CodeName (&list)[N]) { CodeListOf(id, buf, size, list, N); }

// The label of a rating: a field, with the labels of the chosen system behind its arrow when the registry lists it.
void RatingLabelField(const char* id, char* buf, size_t size, float width, const char* agency) {
    const char* labels = nullptr;
    for (const RatingLabels& r : kRatingLabels)
        if (std::strcmp(r.agency, agency) == 0) labels = r.labels;
    if (!labels) { ImGui::SetNextItemWidth(width); ImGui::InputText(id, buf, size); return; }
    const float arrow = ImGui::GetFrameHeight();
    ImGui::PushID(id);
    ImGui::SetNextItemWidth(width - arrow);
    ImGui::InputText(id, buf, size);
    ImGui::SameLine(0, 0);
    ImGui::SetNextWindowSizeConstraints(ImVec2(200 * fl::Scale(), 0), ImVec2(320 * fl::Scale(), 360 * fl::Scale()));
    bool open = false;
    {
        const fl::FloatLook look(10, 10);
        open = ImGui::BeginCombo("##codes", "", ImGuiComboFlags_NoPreview | ImGuiComboFlags_HeightLarge);
    }
    if (open) {
        std::string rest = labels;
        for (size_t p = 0; p <= rest.size();) {
            const size_t q = rest.find(',', p);
            const std::string l = rest.substr(p, q == std::string::npos ? std::string::npos : q - p);
            std::string text = l;
            for (const CodeName& m : kMpaaLabels)   // the MPAA ones are explained
                if (std::strstr(agency, "MPAA/") || std::strstr(agency, "mpaa.org")) if (l == m.code) text += std::string("   ") + tr(m.es, m.en);
            if (ImGui::Selectable(text.c_str(), l == buf)) CopyTo(buf, size, l.c_str());
            if (q == std::string::npos) break;
            p = q + 1;
        }
        ImGui::EndCombo();
    }
    ImGui::PopID();
}

// Field plus arrow in `width` pixels.
template <size_t N> void CodeField(const char* id, char* buf, size_t size, float width, const CodeName (&list)[N], const char* hint = "") {
    const float arrow = ImGui::GetFrameHeight();
    ImGui::PushID(id);
    ImGui::SetNextItemWidth(std::max(ImGui::CalcTextSize("es-419").x + 2 * ImGui::GetStyle().FramePadding.x, width - arrow));
    ImGui::InputTextWithHint(id, hint, buf, size);
    ImGui::SameLine(0, 0);
    CodeList("##codes", buf, size, list);
    ImGui::PopID();
}
