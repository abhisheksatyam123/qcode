#!/usr/bin/env python3
"""
SQLite Model Capabilities Script.
Stores model capabilities for active models (Antigravity, OpenCode Zen, OpenRouter),
and logs official vs estimated data sources in ~/.qcode.db.
"""

import sqlite3
import os
import time

DB_PATH = os.environ.get("QCODE_DB_PATH", os.path.expanduser("~/.qcode.db"))

def init_db():
    conn = sqlite3.connect(DB_PATH)
    cursor = conn.cursor()
    
    # 1. Model Capabilities & Specs Table
    cursor.execute("DROP TABLE IF EXISTS model_capabilities;")
    cursor.execute("""
    CREATE TABLE model_capabilities (
        id INTEGER PRIMARY KEY AUTOINCREMENT,
        provider TEXT NOT NULL,
        model_id TEXT NOT NULL UNIQUE,
        model_name TEXT NOT NULL,
        architecture_info TEXT,
        context_window INTEGER,
        output_limit INTEGER,
        tool_call_supported INTEGER,
        multi_turn_reliable INTEGER,
        verified_benchmark TEXT,
        data_source TEXT,
        rate_limit_category TEXT,
        recommended_for TEXT,
        updated_at INTEGER
    );
    """)

    conn.commit()
    conn.close()

def seed_data():
    conn = sqlite3.connect(DB_PATH)
    cursor = conn.cursor()

    # === Active Model Specifications Data ===
    models_data = [
        ("antigravity", "claude-opus-4-6-thinking", "Claude Opus 4.6 Thinking", "Anthropic Reasoning Model", 200000, 8192, 1, 1, "SWE-bench Verified ~74.5%", "Anthropic Vendor Release", "Internal OAuth (Free)", "Complex Multi-File Refactoring & Architect Reasoning Tasks", int(time.time())),
        ("antigravity", "claude-sonnet-4-6", "Claude Sonnet 4.6", "Anthropic Frontier Model", 200000, 8192, 1, 1, "SWE-bench Verified ~72.7%", "Anthropic Vendor Release", "Internal OAuth (Free)", "Production Agentic Workflows & Autonomous Coding", int(time.time())),
        ("antigravity", "gemini-4-hydrogen", "Gemini 4 Hydrogen", "Google DeepMind Next-Gen Reasoning", 1048576, 65536, 1, 1, "Gemini 4 reasoning benchmark", "Google DeepMind Spec", "Internal OAuth (Free)", "Large-context agentic coding with low/medium/high thinking", int(time.time())),

        # OpenCode Zen / Inference (keyless free tier) — live ids from
        # https://opencode.ai/inference/v1/models (also mirrored at
        # https://opencode.ai/zen/v1/models).
        ("opencode", "big-pickle", "Big Pickle", "big-pickle (OpenCode free pool)", 200000, 32000, 1, 1, "Reasoning model for deliberate analysis, multi-step problem solving, and tool use", "OpenCode Zen API (2026-11-03)", "Free daily quota (resets 00:00 UTC)", "Reasoning model for deliberate analysis, multi-step problem solving, and tool use", int(time.time())),
        ("opencode", "beam-free", "Beam Free", "beam (OpenCode free pool)", 1048576, 131072, 1, 1, "Sparse mixture-of-experts reasoning model with 23B active parameters for coding and agentic workflows", "OpenCode Zen API (2026-11-03)", "Free daily quota (resets 00:00 UTC)", "Sparse mixture-of-experts reasoning model with 23B active parameters for coding and agentic workflows", int(time.time())),
        ("opencode", "flint-40b-free", "Flint 40B Free", "flint (OpenCode free pool)", 262144, 65536, 1, 1, "Open-weight mixture-of-experts model with about 2.5B active parameters for local coding agents", "OpenCode Zen API (2026-11-03)", "Free daily quota (resets 00:00 UTC)", "Open-weight mixture-of-experts model with about 2.5B active parameters for local coding agents", int(time.time())),
        ("opencode", "mimo-v2.6-flash-free", "MiMo-V2.6-Flash Free", "mimo (OpenCode free pool)", 200000, 32000, 1, 1, "MiMo Flash model for multimodal coding agents and long-context automation", "OpenCode Zen API (2026-11-03)", "Free daily quota (resets 00:00 UTC)", "MiMo Flash model for multimodal coding agents and long-context automation", int(time.time())),
        ("opencode", "nemotron-3.5-super-vl-free", "Nemotron 3.5 Super VL Free", "nemotron (OpenCode free pool)", 1048576, 131072, 1, 1, "NVIDIA vision-language reasoning model for text, image, and video understanding and agentic tool use", "OpenCode Zen API (2026-11-03)", "Free daily quota (resets 00:00 UTC)", "NVIDIA vision-language reasoning model for text, image, and video understanding and agentic tool use", int(time.time())),
        ("opencode", "nemotron-3.5-lightning-free", "Nemotron 3.5 Lightning Free", "nemotron (OpenCode free pool)", 262144, 262144, 1, 1, "Fast NVIDIA Nemotron MoE for reliable agentic tasks across enterprise workloads", "OpenCode Zen API (2026-11-03)", "Free daily quota (resets 00:00 UTC)", "Fast NVIDIA Nemotron MoE for reliable agentic tasks across enterprise workloads", int(time.time())),
        ("opencode", "deepseek-v4.1-flash-free", "DeepSeek V4.1 Flash Free", "deepseek-flash (OpenCode free pool)", 200000, 32000, 1, 1, "DeepSeek V4.1 Flash model for reasoning and agentic coding", "OpenCode Zen API (2026-11-03)", "Free daily quota (resets 00:00 UTC)", "DeepSeek V4.1 Flash model for reasoning and agentic coding", int(time.time())),
        ("opencode", "glm-5.3-flash-free", "GLM-5.3-Flash Free", "glm-flash (OpenCode free pool)", 200000, 32000, 1, 1, "Native multimodal GLM model for efficient coding and long-horizon agent tasks", "OpenCode Zen API (2026-11-03)", "Free daily quota (resets 00:00 UTC)", "Native multimodal GLM model for efficient coding and long-horizon agent tasks", int(time.time())),
        ("opencode", "pulse-alpha-free", "Pulse Alpha Free", "OpenCode free pool (OpenCode free pool)", 1048576, 131072, 1, 1, "Stealth reasoning model with text and image input and tool use", "OpenCode Zen API (2026-11-03)", "Free daily quota (resets 00:00 UTC)", "Stealth reasoning model with text and image input and tool use", int(time.time())),

        # OpenRouter Verified Models
        ("openrouter", "nvidia/nemotron-3-ultra-550b-a55b:free", "Nemotron 3 Ultra 550B (Free)", "NVIDIA 550B MoE (55B Active)", 1000000, 65536, 1, 1, "Frontier MoE 1M Context", "NVIDIA Spec via OpenRouter API", "Strict (20 req/min)", "Deep Reasoning & Large File Inspection", int(time.time())),
        ("openrouter", "nvidia/nemotron-3.5-lightning:free", "Nemotron 3.5 Lightning (Free)", "NVIDIA High-Speed Reasoning", 1000000, 65536, 1, 1, "Ultra-Low Latency Agentic", "NVIDIA Spec via OpenRouter API", "Strict (20 req/min)", "Fast Multi-Turn Tools & Real-Time Code Edits", int(time.time())),
        ("openrouter", "nvidia/nemotron-3.5-super-vl:free", "Nemotron 3.5 Super VL (Free)", "NVIDIA 12B Active Multimodal MoE", 1000000, 131072, 1, 1, "Multimodal Frontier 1M Context", "NVIDIA Spec via OpenRouter API", "Strict (20 req/min)", "Multimodal Agent Workflows & Vision Code", int(time.time())),
        ("openrouter", "nvidia/nemotron-3-super-120b-a12b:free", "Nemotron 3 Super 120B (Free)", "NVIDIA 120B MoE (12B Active)", 262144, 235929, 1, 1, "Hybrid Mamba-Transformer MoE", "NVIDIA Spec via OpenRouter API", "Strict (20 req/min)", "Multi-agent Compute Efficiency Tasks", int(time.time())),
        ("openrouter", "nvidia/nemotron-3-nano-omni-30b-a3b-reasoning:free", "Nemotron 3 Nano Omni 30B (Free)", "NVIDIA 30B MoE (3B Active) Omni", 256000, 65536, 1, 1, "Ultra-Efficient Multimodal Reasoning", "NVIDIA Spec via OpenRouter API", "Strict (20 req/min)", "Fast Lightweight Tool Calls & Autocomplete", int(time.time())),
        ("openrouter", "thinkingmachines/inkling:free", "Thinking Machines Inkling (Free)", "Thinking Machines 41B Active MoE", 1048576, 262144, 1, 1, "Multimodal 1M Context Open-Weight", "Thinking Machines via OpenRouter API", "Strict (20 req/min)", "High Context Multimodal Reasoning & Tasks", int(time.time())),
        ("openrouter", "thinkingmachines/inkling-small:free", "Thinking Machines Inkling Small (Free)", "Thinking Machines Compact Multimodal MoE", 1048576, 262144, 1, 1, "Compact 1M Multimodal Model", "Thinking Machines via OpenRouter API", "Strict (20 req/min)", "Fast High-Context Multimodal Inspection", int(time.time())),
        ("openrouter", "poolside/laguna-s-2.1:free", "Poolside Laguna S 2.1 (Free)", "Poolside 118B MoE (8B Active)", 262144, 32768, 1, 1, "70.2% on Terminal-Bench 2.1", "Poolside Official Spec via OpenRouter API", "Strict (20 req/min)", "Iterative Code Modifications & Diffs", int(time.time())),
        ("openrouter", "poolside/laguna-xs-2.1:free", "Poolside Laguna XS 2.1 (Free)", "Poolside 33B MoE (3B Active)", 262144, 32768, 1, 1, "Laguna XS.2 Successor", "Poolside Official Spec via OpenRouter API", "Strict (20 req/min)", "Lightweight Code Edits & Fast Iteration", int(time.time())),
        ("openrouter", "cohere/north-mini-code:free", "Cohere North Mini Code (Free)", "Cohere 30B MoE (3B Active)", 256000, 64000, 1, 1, "Cohere Debut Sparse MoE", "Cohere Spec via OpenRouter API", "Strict (20 req/min)", "Fast Command Execution & Auto-complete", int(time.time())),
        ("openrouter", "dots-studio/dots-3-note-preview:free", "Dots Studio 3 Note (Free)", "Dots Studio High Context", 512000, 460800, 1, 1, "512K High Context Preview", "Dots Studio Spec via OpenRouter API", "Strict (20 req/min)", "Large Document & Payload Inspection", int(time.time())),
        ("openrouter", "google/gemma-4-26b-a4b-it:free", "Google Gemma 4 26B A4B (Free)", "Google Gemma 4 MoE Architecture", 262144, 32768, 1, 1, "Gemma 4 Multimodal Reasoning", "Google via OpenRouter API", "Strict (20 req/min)", "Multimodal Instruction & Code Tasks", int(time.time())),
        ("openrouter", "google/gemma-4-31b-it:free", "Google Gemma 4 31B (Free)", "Google Gemma 4 31B Dense Architecture", 262144, 32768, 1, 1, "Gemma 4 31B Instruction Benchmark", "Google via OpenRouter API", "Strict (20 req/min)", "Dense General Reasoning & Code Refactoring", int(time.time())),
        ("openrouter", "liquid/lfm-2.5-2.6b:free", "LiquidAI LFM 2.5 2.6B (Free)", "Liquid AI Compact Reasoning Architecture", 65536, 8192, 1, 1, "Ultra-Compact Liquid Neural Network", "Liquid AI via OpenRouter API", "Strict (20 req/min)", "Ultra-Fast Compact Tool Calls & Agents", int(time.time())),
        ("openrouter", "google/gemini-4-argon", "Google Gemini 4 Argon", "Google Next-Gen Argon Architecture", 1048576, 65536, 1, 1, "Google Argon Reasoning Benchmark", "Google via OpenRouter API", "Standard", "Deep Multi-Turn Agentic Engineering & Code", int(time.time()))
    ]

    for row in models_data:
        cursor.execute("""
        INSERT INTO model_capabilities 
        (provider, model_id, model_name, architecture_info, context_window, output_limit, tool_call_supported, multi_turn_reliable, verified_benchmark, data_source, rate_limit_category, recommended_for, updated_at)
        VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?);
        """, row)

    conn.commit()
    conn.close()

def display():
    conn = sqlite3.connect(DB_PATH)
    cursor = conn.cursor()
    
    print("\n" + "=" * 125)
    print("1. ACTIVE MODEL CAPABILITIES TABLE")
    print("=" * 125)
    cursor.execute("""
    SELECT provider, model_id, architecture_info, context_window, multi_turn_reliable, verified_benchmark, recommended_for 
    FROM model_capabilities 
    ORDER BY provider, context_window DESC
    """)
    rows = cursor.fetchall()
    print(f"{'Provider':<11} | {'Model ID':<35} | {'Architecture / Active Params':<35} | {'Context':<7} | {'MultiTurn':<9} | {'Verified Spec / Metric':<28} | {'Recommended For'}")
    print("-" * 145)
    for prov, mid, arch, ctx, multiturn, bench, rec in rows:
        mt_str = "Reliable" if multiturn else "Unstable"
        ctx_str = f"{ctx//1000}K" if ctx < 1000000 else f"{ctx//1000000}M"
        print(f"{prov:<11} | {mid:<35} | {arch:<35} | {ctx_str:<7} | {mt_str:<9} | {bench:<28} | {rec}")
    print("=" * 145 + "\n")
    conn.close()

if __name__ == "__main__":
    init_db()
    seed_data()
    display()
