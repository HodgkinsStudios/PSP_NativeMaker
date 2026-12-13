#pragma once
#include "psp_nativemaker/clock.hpp"
#include "psp_nativemaker/savedata.hpp"
#include <optional>
#include <string>
#include <vector>
namespace psp_nativemaker {
// Host owns presentation and input; guest owns dialog lifecycle and output ABI.
class UtilityDialogs {
public:
    enum class Status:std::uint32_t{None=0,Initialize=1,Running=2,Finished=3,Shutdown=4};
    struct OskField {std::u16string description,initial;std::uint32_t max_chars{},input_type{},language{};};
    struct OskRequest{std::vector<OskField> fields;};
    enum class MessageButton:std::uint32_t{YesOrOk=1,No=2,Cancel=3};
    struct MessageRequest {std::string text,ok_label,cancel_label;std::uint32_t error_code{};bool is_error{},yes_no{},ok{},can_cancel{},default_no{};};
    UtilityDialogs(psprecomp::Runtime&,std::shared_ptr<VirtualClock>,bool osk_enabled=false,std::shared_ptr<SavedataStore> savedata={},bool message_enabled=false);
    // Explicit host response; no automatic acknowledgement. Writes occur on guest Update.
    std::optional<MessageRequest> pending_message();
    bool submit_message(MessageButton);
    std::optional<OskRequest> pending_osk();
    // False on invalid input/status. No guest memory is changed until Update.
    bool submit_osk(std::vector<std::u16string> fields,bool cancelled=false);
    void install_imports(const std::shared_ptr<UtilityDialogs>&);
private:
    enum class Kind{None,Osk,Savedata,Message};
    struct Field {OskField value;std::uint32_t address{},output{},length{},limit{};};
    struct Osk{std::uint32_t params{},fields_ptr{};std::vector<Field> fields;std::optional<std::vector<std::u16string>> response;bool cancelled{};};
    struct Save{std::uint32_t params{},buffer{},capacity{},size{};bool write{},overwrite{};SaveKey key;std::array<std::uint8_t,1536> snapshot{};};
    struct Message{std::uint32_t params{},size{};MessageRequest request;std::vector<std::uint8_t> snapshot;std::optional<MessageButton> response;bool aborted{};};
    psprecomp::Runtime &rt_;std::shared_ptr<VirtualClock> clock_;bool osk_enabled_,message_enabled_;std::shared_ptr<SavedataStore> store_;
    Kind kind_=Kind::None;Status status_=Status::None;std::uint64_t deadline_{};std::optional<Osk> osk_;std::optional<Save> save_;std::optional<Message> message_;
    bool message_intact()const;
    std::uint32_t message_init(std::uint32_t);
    std::uint32_t message_update(std::uint32_t);
    std::uint32_t message_abort();
    void refresh();
    void set_status(Status);
    bool descriptor_intact()const;
    std::uint32_t savedata_init(std::uint32_t);
    std::uint32_t savedata_update(std::uint32_t);
    std::uint32_t osk_init(std::uint32_t);
    std::uint32_t osk_update(std::uint32_t);
    std::uint32_t get_status(Kind);
    std::uint32_t shutdown(Kind);
};
std::shared_ptr<UtilityDialogs> install_utility_dialogs(psprecomp::Runtime&,const std::shared_ptr<VirtualClock>&,bool osk_enabled=false,std::shared_ptr<SavedataStore> savedata={},bool message_enabled=false);
}
