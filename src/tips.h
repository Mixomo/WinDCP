// Hover explanations for every control, in one place. Dear ImGui reports each item it draws (the test engine hooks), so
// the texts are looked up by widget label and no call site has to carry its own.
#pragma once

#include <string>
#include <vector>

struct ImRect;

namespace tips {

void Enable();                                       // after ImGui::CreateContext
void Offer(const char* label);                       // for the item just drawn, under this label
void BeginRow(const char* title, const char* desc);  // controls of a row without a text of their own show the row's
void EndRow();
void CheckBounds(unsigned int id, const ImRect& bb);
void NameOverflow(unsigned int id, const char* label);
void Show();                                         // once per frame, after everything has been drawn

void StartAudit();                                   // layout check: collect the controls that have no text of their own
std::vector<std::string> AuditReport();
std::vector<std::string> TakeOverflow();             // controls of this frame that reach past the side of their area

}
