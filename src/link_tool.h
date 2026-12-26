#ifndef BID_LINK_TOOL_H
#define BID_LINK_TOOL_H

typedef enum { TOOL_OK, TOOL_MISSING, TOOL_FAILED } ToolResult;

ToolResult invoke_tool(char **args);

#endif
